#!/usr/bin/env python3
"""S25's mutation pass: one defect at a time, in a scratch worktree, against the suites that hold the heightmap terrain.

    python3 run_mutants.py --repo <checkout> --build <its Release build tree> --scratch <a scratch worktree at the same commit>
                           [--only M01,M05] [--patches <dir to write the .patch files>] [--list] [--sweep]

For each mutant it (1) applies one textual replacement to a source file of the SCRATCH worktree (the text must occur exactly once, so a
mutant cannot silently apply to the wrong place or to nothing), (2) writes the unified diff to <patches>/<id>.patch, (3) compiles ONLY the
translation unit that holds it with the flags the real build used (taken from `ninja -t commands`, the precompiled header and -Werror
included, so a mutant that merely trips a warning is not counted as caught): the .cpp itself, or, for a mutant in a header, the suite's
own translation unit (test_heightmap.cpp) against the scratch copy of the header, (4) links the already built suites against the mutated
object ahead of libSupersonicCore.a (or in the place of the suite's own object), (5) runs each from the checkout's root and records what
failed, and (6) puts the scratch file back. A mutant that no suite fails is printed SURVIVED: a finding, to be answered with a test or with
the reason it cannot be seen (an EQUIVALENT mutant). The checkout itself is never written; remove the scratch worktree when done.
Nothing here is a gate: it is the tool that produced docs/planning/2026-12-21-s25-mutants/README.md's table.
"""
import argparse
import difflib
import os
import re
import shlex
import subprocess
import sys

IMG = "src/core/HeightmapImage.cpp"
SYS = "src/core/HeightmapTerrainSystem.cpp"
SYSH = "src/core/HeightmapTerrainSystem.hpp"
CACHE = "src/core/HeightfieldCache.cpp"
HASH = "src/core/StateHash.cpp"
CODEC = "src/core/ComponentCodec.cpp"
RELOAD = "src/core/AssetReload.cpp"
TERRAIN = "src/core/TerrainGenerator.cpp"
FIELD = "src/core/Heightfield.cpp"

HEADERS = {SYSH}

# (id, file, old text, new text, what it breaks). `old` must occur exactly once in the file.
MUTANTS = [
    # ---- the decoder ----
    ("M01", IMG, "if (is(\".r16\") || is(\".raw\")) return Format::Raw16;", "if (is(\".r16\")) return Format::Raw16;",
     "FormatOfPath: a .raw file is not a heightmap"),
    ("M02", IMG, "return ext.size() == lower.size() &&\n               std::equal(ext.begin(), ext.end(), lower.begin(), [](char a, char b) { return static_cast<char>(std::tolower(static_cast<unsigned char>(a))) == b; });",
     "return ext.size() == lower.size() &&\n               std::equal(ext.begin(), ext.end(), lower.begin(), [](char a, char b) { return a == b; });",
     "FormatOfPath: the extension is case-sensitive (Terrain.PNG is not a heightmap)"),
    ("M03", IMG, "    if (slash != std::string_view::npos && dot < slash) return Format::Unknown;\n", "    (void)slash;\n",
     "FormatOfPath: a dot in a folder name is taken for the extension (maps.v2/hills)"),
    ("M04", IMG, "    word(image.maxSample);\n", "",
     "ContentHash: white is not hashed (an 8-bit and a 16-bit picture of the same numbers hash alike)"),
    ("M05", IMG, "        byte(static_cast<uint8_t>(sample >> 8));\n", "",
     "ContentHash: the high byte of a sample is not hashed"),
    ("M06", IMG, "    word(image.depth);\n", "",
     "ContentHash: the depth is not hashed (a 3 x 4 and a 3 x 2 of the same twelve numbers...)"),
    ("M07", IMG, "return hash == 0 ? 1 : hash;\n}\n\nfloat Heightmap::HeightOf", "return hash;\n}\n\nfloat Heightmap::HeightOf",
     "ContentHash: zero is not remapped to one (reaching zero is one in 2^64, so this should be EQUIVALENT)"),
    ("M08", IMG, "/ static_cast<double>(maxSample));", "/ 65535.0 + 0.0 * maxSample);",
     "HeightOf: white is 65535 for an 8-bit picture too (a 255 is nearly black)"),
    ("M09", IMG, "return static_cast<float>(static_cast<double>(sample) * static_cast<double>(heightScale) / static_cast<double>(maxSample));",
     "return static_cast<float>(sample) * heightScale / static_cast<float>(maxSample);",
     "HeightOf: the conversion in float (rounds three times, not once: last-bit differences on some samples)"),
    ("M10", IMG, "    if (!std::isfinite(heightScale)) {\n        error = \"the height scale is not a finite number\";\n        return false;\n    }\n", "",
     "ToHeights: a NaN height scale reaches the grid"),
    ("M11", IMG, "out.samples[i] = static_cast<uint16_t>(bytes[2 * i] | (bytes[2 * i + 1] << 8));", "out.samples[i] = static_cast<uint16_t>((bytes[2 * i] << 8) | bytes[2 * i + 1]);",
     "DecodeRaw16: the samples are read big-endian"),
    ("M12", IMG, "if (bytes == nullptr || size != expected) {", "if (bytes == nullptr || size < expected) {",
     "DecodeRaw16: a file LONGER than 2 x Width x Depth is accepted (read as the top-left corner of a bigger map)"),
    ("M13", IMG, "    out.maxSample = 65535;\n    out.samples.resize(static_cast<size_t>(width) * depth);", "    out.maxSample = 65536;\n    out.samples.resize(static_cast<size_t>(width) * depth);",
     "DecodeRaw16: white is 65536 (the whitest sample is not the height scale)"),
    ("M14", IMG, "if (channels != 1 && channels != 2) {", "if (channels > 4) {",
     "DecodePng: a colour picture is accepted and averaged to gray"),
    ("M15", IMG, "if (decodedWidth != width || decodedHeight != height) {\n            error = \"the PNG decoded to another size than its header claims\";\n            return false;\n        }\n        out.samples.assign",
     "if (false) {\n            error = \"the PNG decoded to another size than its header claims\";\n            return false;\n        }\n        out.samples.assign",
     "DecodePng: the 16-bit decode is not checked against the header (a lying header; should be EQUIVALENT for a file stb reads, since stb gives both from one header)"),
    ("M16", IMG, "width * depth > TerrainGenerator::kMaxHeightfieldCells) {", "width * depth >= TerrainGenerator::kMaxHeightfieldCells) {",
     "sizeIsAcceptable: the cell cap is exclusive (the largest grid the solver builds is refused)"),
    ("M17", IMG, "    if (fileBytes % 2 != 0) return 0;\n", "",
     "InferSquareSide: an odd length is read as the even one below it"),
    ("M18", IMG, "if (samples < 4 || samples > TerrainGenerator::kMaxHeightfieldCells) return 0;", "if (samples < 4 || samples > 2 * TerrainGenerator::kMaxHeightfieldCells) return 0;",
     "InferSquareSide: a file of up to twice the cell cap still names its side (the cell cap is the only bound the side cap does not already give)"),
    ("M19", IMG, "if (static_cast<uint64_t>(size) > maxBytes) {", "if (static_cast<uint64_t>(size) >= maxBytes) {",
     "readWholeFile: the byte limit is exclusive (a file exactly at the limit is refused)"),
    ("M20", IMG, "    if (size == 0) {\n        error = \"the file is empty\";\n        return false;\n    }\n", "",
     "readWholeFile: an empty file is handed to the decoder (and refused there with another sentence)"),
    ("M21", IMG, "const bool ok = format == Format::Png ? DecodePng(", "const bool ok = format == Format::Raw16 ? DecodePng(",
     "Load: the two decoders are swapped"),
    # ---- the bake ----
    ("M22", SYS, "if (vertexCount > maxVertices) {", "if (vertexCount >= maxVertices) {",
     "Bake: the vertex cap is exclusive (1025 x 1025 is refused at exactly 1,050,625)"),
    ("M23", SYS, "vertex.normal = glm::normalize(glm::vec3(-dx, 1.0f, -dz));", "vertex.normal = glm::normalize(glm::vec3(dx, 1.0f, dz));",
     "Bake: the normal leans down the slope (a lit hill is lit from below)"),
    ("M24", SYS, "const float dx = (heightAt(x1, z) - heightAt(x0, z)) / static_cast<float>(x1 - x0);", "const float dx = (heightAt(x1, z) - heightAt(x0, z)) / 2.0f;",
     "Bake: an edge vertex's slope is divided by two cells but spans one"),
    ("M25", SYS, "static_cast<float>(x) / static_cast<float>(width - 1), static_cast<float>(z)", "static_cast<float>(x) / static_cast<float>(width), static_cast<float>(z)",
     "Bake: the texture coordinate never reaches 1 along x"),
    ("M26", SYS, "            out.indices[at++] = topRight;\n            out.indices[at++] = bottomLeft;\n            out.indices[at++] = bottomRight;",
     "            out.indices[at++] = bottomLeft;\n            out.indices[at++] = topRight;\n            out.indices[at++] = bottomRight;",
     "Bake: the second triangle of a quad is wound the other way (half the terrain is back-face culled)"),
    ("M27", SYS, "vertex.pos = field.VertexAt(x, z);", "vertex.pos = glm::vec3(static_cast<float>(x), heightAt(x, z), static_cast<float>(z));",
     "Bake: the vertex is at its grid index, not where the collider centres it (the surface and the solid disagree by half the map)"),
    ("M28", SYS, "    out.computeBounds();\n", "",
     "Bake: the bounds are never computed (the mesh is culled by an empty box)"),
    ("M29", SYS, "    mix(&maxVertices, sizeof(maxVertices));\n", "    (void)maxVertices;\n",
     "ChangeKey: the cap is not in the key (raising HeightmapMeshSettings::maxVertices never rebakes a refused map)"),
    ("M30", SYS, "        mix(&digest.contentHash, sizeof(digest.contentHash));\n", "",
     "ChangeKey: the file's content is not in the key (a hot-reloaded file keeps its old mesh)"),
    ("M31", SYS, "    mix(&collider.heightScale, sizeof(collider.heightScale));\n", "",
     "ChangeKey: the height scale is not in the key (a slider moves the solid and not the surface)"),
    ("M32", SYS, "if (collider.sourcePath.empty() || Heightmap::FormatOfPath(collider.sourcePath) == Heightmap::Format::Raw16) {", "if (true) {",
     "ChangeKey: a PNG's rebake follows the Width and Depth it ignores (a mesh rebaked, re-uploaded and flashed for nothing)"),
    ("M33", SYS, "return \"heightmap:\" + std::to_string(static_cast<uint32_t>(entt::to_entity(entity)));", "(void)entity; return \"heightmap:\";",
     "MeshKey: every terrain shares one mesh slot (two terrains draw the last one baked)"),
    ("M34", SYS, "if ((largest - smallest) <= largest * 1e-3f) return {};", "if ((largest - smallest) <= largest * 1e-1f) return {};",
     "NonUniformScaleWarning: a 9 percent difference between axes is called uniform"),
    ("M35", SYS, "const float x = std::abs(scale.x), y = std::abs(scale.y), z = std::abs(scale.z);", "const float x = scale.x, y = scale.y, z = scale.z;",
     "NonUniformScaleWarning: a mirrored scale (-2, 2, 2) is called non-uniform (the sign is not a size)"),
    ("M36", SYS, "    } else if (fileBytes != 0) {\n        adoption.note =", "    } else if (fileBytes == 0) {\n        adoption.note =",
     "AdoptSource: the note for an unreadable file and the one for a file that is not a square swap their cases"),
    ("M37", SYS, "    adoption.accepted = true;\n    collider.sourcePath = path;\n", "    collider.sourcePath = path;\n    adoption.accepted = true;\n    if (format == Heightmap::Format::Png) { collider.width = 2; }\n",
     "AdoptSource: dropping a PNG changes the collider's Width (its own size is the picture's; the author's number is theirs)"),
    # ---- the sync (a template in the header: the suite's own translation unit is recompiled) ----
    ("M38", SYSH, "        if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n        auto& renderable = registry.get<RenderableComponent>(entity);",
     "        if (anyInactive && false) continue;\n        auto& renderable = registry.get<RenderableComponent>(entity);",
     "Sync: a switched-off terrain is baked and drawn"),
    ("M39", SYSH, "            renderable.meshID = entry.meshID;\n            continue;\n        }\n\n        const std::string meshKey", "            continue;\n        }\n\n        const std::string meshKey",
     "Sync: a renderable that was removed and added again is not handed its mesh (the key did not change)"),
    ("M40", SYSH, "        } else if (existing == kNoMesh) {\n            entry.meshID = meshes.Upload(meshKey, data);\n        } else {",
     "        } else if (true) {\n            entry.meshID = meshes.Upload(meshKey, data);\n        } else {",
     "Sync: a changed terrain is uploaded as a new mesh every time (the registry never recycles an id)"),
    ("M41", SYSH, "            entry.meshID = kNoMesh;\n            const RenderableComponent blank;", "            const RenderableComponent blank;",
     "Sync: a grid that bakes to nothing keeps its OLD mesh id (a refused terrain still draws the last good one)"),
    ("M42", SYSH, "renderable != nullptr && renderable->meshID == it->second.meshID) {", "renderable != nullptr) {",
     "Sync: a terrain that left hands back whatever mesh its renderable holds now, not the terrain's own"),
    ("M43", SYSH, "    if (!any) return;\n\n    for (auto entity : registry.view<MeshComponent, RenderableComponent>()) {", "\n    for (auto entity : registry.view<MeshComponent, RenderableComponent>()) {",
     "Sync: with no terrain left the walk goes on (should be EQUIVALENT: the loop owns nothing)"),
    ("M44", SYSH, "        entry.said = false;\n    }\n}", "    }\n}",
     "Sync: a refusal is said once EVER and not once per change (a fixed map says nothing when it breaks again)"),
    ("M45", SYSH, "        if (firstSight) {\n            if (const auto* transform", "        if (!firstSight) {\n            if (const auto* transform",
     "Sync: the non-uniform scale is warned about on every frame after the first"),
    ("M46", SYSH, "    if (!any && (state == nullptr || state->entries.empty())) return;", "    if (!any) return;",
     "Sync: the last terrain to leave is not handed back (the step-4 defect the real renderer's test found)"),
    # ---- the cache ----
    ("M47", CACHE, "        ++m_imageDecodes;\n", "",
     "imageOf: decodes are not counted (the suites' proof that a file is read once)"),
    ("M48", CACHE, "    found->second.lastUsed = m_generation;\n    return found->second;", "    return found->second;",
     "imageOf: a picture's last use is not recorded (Trim drops the ones in use past eight files)"),
    ("M49", CACHE, "    for (auto it = m_images.begin(); it != m_images.end();) {\n        if (it->first.path == path) {", "    for (auto it = m_images.begin(); it != m_images.end();) {\n        if (false) {",
     "Invalidate: the picture stays (only the grids go), so the next Get rebuilds from the OLD pixels"),
    ("M50", CACHE, "        if (it->first.source == path) {\n            it = m_fields.erase(it);", "        if (false) {\n            it = m_fields.erase(it);",
     "Invalidate: the grids stay (only the picture goes), so the solver keeps colliding the old surface"),
    ('M51', CACHE, "    // The grid's own size is the collider's, unless a picture says its own: a PNG's key carries none, so 64 x 64 and 128 x 128 on one PNG are one grid.\n    const KeyView view{collider.sourcePath, shape.sourced ? shape.width : collider.width, shape.sourced ? shape.depth : collider.depth, collider.heightScale,", "    // The grid's own size is the collider's, unless a picture says its own: a PNG's key carries none, so 64 x 64 and 128 x 128 on one PNG are one grid.\n    const KeyView view{collider.sourcePath, collider.width, collider.depth, collider.heightScale,",
     "Get: a PNG's grid is keyed by the collider's ignored Width and Depth (one grid per number, and a rebake for nothing)"),
    ("M52", CACHE, "    if (shape.sourced && Heightmap::FormatOfPath(collider.sourcePath) == Heightmap::Format::Raw16) {", "    if (shape.sourced) {",
     "shapeOf: a PNG is keyed by the collider's size too (one picture decoded once per authored Width)"),
    ("M53", CACHE, "    digest.sourced = true;\n", "",
     "DigestOf: the digest never says a file is named"),
    ("M54", CACHE, "    if (source.image.valid()) {\n        digest.ok = true;", "    if (true) {\n        digest.ok = true;",
     "DigestOf: a file that failed to decode reads as ok with the hash zero"),
    ("M55", CACHE, "if (m_images.size() > kMaxImages) {", "if (m_images.size() >= kMaxImages) {",
     "Trim: pictures are let go at eight and not above eight"),
    ('M56', CACHE, 'if (m_fields.size() >= kMaxFields || FieldBytes() > kMaxFieldBytes) {', 'if (m_fields.size() >= kMaxFields) {',
     'Trim: the byte bound on the grids is gone (thirty 2049 x 2049 grids are half a gigabyte)'),
    # ---- the hash, the codec, the reload, the generated heights ----
    ("M57", HASH, "                const unsigned char status = digest.ok ? 1u : 0u;\n                hash = mix(hash, &status, 1);\n", "",
     "StateHash: whether the file could be read is not folded (a replay with no file agrees with the recording that had one if the hash were zero)"),
    ("M58", HASH, "                hash = mix(hash, &digest.contentHash, sizeof(digest.contentHash));\n", "",
     "StateHash: the file's content is not folded (another map of the same size hashes alike)"),
    ("M59", HASH, "terrain != nullptr && !terrain->sourcePath.empty()) {", "terrain != nullptr) {",
     "StateHash: a procedural terrain is folded as a source that failed (every hash of a world with a terrain moves)"),
    ("M60", CODEC, "        terrain.sourcePath = readAssetRef(node[\"HeightfieldCollider\"], \"Source\");\n", "",
     "codec: the Source of a collider is not read back"),
    ("M61", CODEC, "            writeAssetRef(out, indent, \"Source\", terrain->sourcePath, \",\\n\");\n", "",
     "codec: the Source of a collider is not written"),
    ("M62", CODEC, "            out << indent << \"\\\"HeightfieldCollider\\\": {\\n\";\n            writeAssetRef(out, indent, \"Source\", terrain->sourcePath, \",\\n\");\n            out << indent << \"  \\\"Width\\\": \" << terrain->width << \",\\n\"\n                << indent << \"  \\\"Depth\\\": \" << terrain->depth << \",\\n\"",
     "            out << indent << \"\\\"HeightfieldCollider\\\": {\\n\";\n            writeAssetRef(out, indent, \"Source\", terrain->sourcePath, \",\\n\");\n            out << indent << \"  \\\"Width\\\": \" << terrain->width << \",\\n\"\n                << indent << \"  \\\"Depth\\\": \" << 64 << \",\\n\"",
     "codec: a sourced collider writes a Depth of 64 (a raw file that is not square is read back wrong and refused)"),
    ("M63", RELOAD, "    outcome.reloaded |= targets.InvalidateHeightmap(path);\n", "",
     "AssetReload: a changed heightmap file is not announced to the cache's owner"),
    ("M64", TERRAIN, "return (DetMath::sin(x * 0.2f) + DetMath::cos(z * 0.2f)) * heightScale;", "return (DetMath::sin(x * 0.2f) + DetMath::cos(z * 0.2f)) * heightScale * 1.0000001f;",
     "SampleHeight: a scale that is not the author's by one part in ten million (the pinned trails and the mesh/collider agreement)"),
    ("M65", TERRAIN, "return (DetMath::sin(x * 0.2f) + DetMath::cos(z * 0.2f)) * heightScale;", "return (std::sin(x * 0.2f) + std::cos(z * 0.2f)) * heightScale;",
     "SampleHeight: back to libm (the move step 1 made; may be EQUIVALENT on this libm, which is the point of pinning the table)"),
    ("M66", FIELD, "        if (!std::isfinite(height)) return false;\n", "        if (!std::isfinite(height) && false) return false;\n",
     "Heightfield::Build: a height that is not finite reaches the grid (step 1's refusal)"),
    # ---- the review pass (22 December 2026): the cache's reads and budget, the NaN sentence, the raw length, the PNG's pixel data ----
    ('M67', CACHE, 'if (it->second.lastUsed + 1 < m_generation) it = m_fields.erase(it);', 'if (true) it = m_fields.erase(it);',
     'Trim: every grid goes once over the bound (the old drop-all: a working set over the budget is rebuilt on every step)'),
    ('M68', CACHE, 'if (it->second.lastUsed + 1 < m_generation) it = m_fields.erase(it);', 'if (it->second.lastUsed < m_generation) it = m_fields.erase(it);',
     'Trim: the grids the last step asked for go too (off by one generation)'),
    ('M69', CACHE, '        existing->second.lastUsed = m_generation;\n        // An entry that failed to build', '        // An entry that failed to build',
     'Get: a hit does not stamp the grid (a grid asked for every step looks unused and is dropped over the bound)'),
    ('M70', CACHE, '    entry.lastUsed = m_generation;\n    return buildInto', '    return buildInto',
     'Get: a grid just made is not stamped (it is dropped at the next Trim even though it was asked for)'),
    ('M71', CACHE, '    return buildInto(collider, shape.sourced, shape.width, shape.depth, m_scratch) ? &m_scratch : nullptr;', '    return Get(collider);',
     'Read: keeps what it makes (an edit-mode drag grows the cache again)'),
    ('M72', SYS, '    const HeightfieldCache::SourceDigest digest = HeightfieldCache::DigestOf(registry, collider);\n    if (!digest.ok) {', '    HeightfieldCache::For(registry).Get(collider);\n    const HeightfieldCache::SourceDigest digest = HeightfieldCache::DigestOf(registry, collider);\n    if (!digest.ok) {',
     'Summarize: builds a grid on every frame the inspector is drawn (and keeps it)'),
    ('M73', SYSH, 'HeightfieldCache::For(registry).Read(*collider);', 'HeightfieldCache::For(registry).Get(*collider);',
     'Sync: asks with Get, which keeps what it reads (an edit-mode drag grows the cache again)'),
    ('M74', CACHE, '    if (!scaleOk && (said & 1u) == 0) {', '    if (!scaleOk) {',
     'CheckNumbers: a NaN scale is said on every step'),
    ('M75', CACHE, '        if (!m_saidNotFinite.empty()) m_saidNotFinite.erase(collider.sourcePath);', '        (void)0;',
     'CheckNumbers: a number that was fixed and breaks again is not said again'),
    ('M76', CACHE, '    if (collider.sourcePath.empty()) return false;\n    uint8_t& said', '    uint8_t& said',
     "CheckNumbers: a procedural terrain with a NaN scale says it, with no file's name"),
    ('M77', IMG, '        if (size != 2ull * rawWidth * rawDepth) {', '        if (false) {',
     "Load: a raw file's length is not checked before it is read (a 200 MB file is read to say it is not 8 x 8)"),
    ('M78', IMG, '        if (!sizeIsAcceptable(rawWidth, rawDepth, why)) return false;\n        if (size != 2ull', '        if (size != 2ull',
     'Load: the size the collider claims is not held to the caps before the file is read'),
    ('M79', IMG, 'std::max<uint64_t>(4096, expected / 32);', '0;',
     'DecodePng: no slack (a file with a few zeros after its pixel data, which stb reads, is refused)'),
    ('M80', IMG, 'std::max<uint64_t>(4096, expected / 32);', 'std::max<uint64_t>(4096, expected * 4);',
     "DecodePng: the slack is four times the picture (a bomb of a few times the picture's size gets through)"),
    ('M81', IMG, '(static_cast<int64_t>(width) - kXStart[pass] + kXStep[pass] - 1) / kXStep[pass]', '(static_cast<int64_t>(width) - kXStart[pass]) / kXStep[pass]',
     "pngScanlineBytes: an Adam7 pass's width is rounded down, not up"),
    ('M82', IMG, 'return static_cast<uint64_t>(h) * static_cast<uint64_t>(1 + ((w * bitsPerPixel + 7) >> 3));', 'return static_cast<uint64_t>(h) * static_cast<uint64_t>((w * bitsPerPixel + 7) >> 3);',
     'pngScanlineBytes: the filter byte of every row is not counted'),
    ('M83', IMG, 'static_cast<uint64_t>(1 + ((w * bitsPerPixel + 7) >> 3))', 'static_cast<uint64_t>(1 + ((w * bitsPerPixel) >> 3))',
     'pngScanlineBytes: a row of low-bit pixels is not rounded up to a whole byte'),
    ('M84', IMG, '        if (expected > static_cast<uint64_t>(stream.length) * 1040 + 1024) {', '        if (false) {',
     'DecodePng: a stream too short for the picture is not refused from the sizes (the claim is allocated and inflated first)'),
    ('M85', IMG, '        if (static_cast<uint64_t>(got) < expected) {', '        if (false) {',
     'DecodePng: a stream that inflates to less than the picture is left to stb to refuse (a refusal either way: the sentence differs)'),
    ('M86', IMG, '    if (pieces == 1) {\n        out.data = firstPiece;', '    if (true) {\n        out.data = firstPiece;',
     'walkPng: only the first IDAT chunk is the stream (a picture in several chunks is cut short)'),
    ('M87', IMG, '        if (std::memcmp(type, "IEND", 4) == 0) break;\n', '',
     'walkPng: IEND does not end the walk (what follows it is read as chunks)'),
    ('M88', IMG, '        if (std::memcmp(type, "CgBI", 4) == 0) {', '        if (false) {',
     'walkPng: an iPhone PNG is not recognised by its first chunk'),
    ('M89', IMG, '    g_bytesRead.fetch_add(static_cast<uint64_t>(file.gcount()), std::memory_order_relaxed);\n', '',
     "readWholeFile: the bytes read are not counted (the suites' proof that a refused file was not read)"),
    ('M90', CACHE, '        digest.width = source.image.width;\n        digest.depth = source.image.depth;\n', '',
     "DigestOf: the picture's size is not reported (the inspector shows 0 x 0)"),
]

# THE STATEMENT SWEEP (`--sweep`): one statement of the pure functions whose bits a hash or a replay depends on, deleted at a time. `new` is empty
# unless the deletion would not compile (an unused variable under -Werror), where the statement is replaced by the nearest thing that does nothing.
SWEEP = [
    # ContentHash
    ("S01", IMG, "    uint64_t hash = 14695981039346656037ull;\n", "    uint64_t hash = 0;\n", "ContentHash: the offset basis is zero"),
    ("S02", IMG, "        hash ^= b;\n", "        (void)b;\n", "ContentHash: no byte is mixed in"),
    ("S03", IMG, "        hash *= 1099511628211ull;\n", "", "ContentHash: no multiply"),
    ("S04", IMG, "        for (int i = 0; i < 4; ++i) byte(static_cast<uint8_t>(value >> (8 * i)));\n", "        (void)value;\n", "ContentHash: a word is not hashed"),
    ("S05", IMG, "    word(image.width);\n", "", "ContentHash: the width is not hashed"),
    ("S06", IMG, "        byte(static_cast<uint8_t>(sample & 0xFFu));\n", "", "ContentHash: the low byte of a sample is not hashed"),
    # HeightOf, ToHeights
    ("S07", IMG, "    return static_cast<float>(static_cast<double>(sample) * static_cast<double>(heightScale) / static_cast<double>(maxSample));\n", "    (void)sample; (void)maxSample; (void)heightScale;\n    return 0.0f;\n", "HeightOf: the one statement"),
    ("S08", IMG, "    heights.clear();\n    if (!image.valid()) {", "    if (!image.valid()) {", "ToHeights: the output is not cleared on entry"),
    ("S09", IMG, "    if (!image.valid()) {\n        error = \"the heightmap holds no samples\";\n        return false;\n    }\n", "", "ToHeights: an empty picture is converted"),
    ("S10", IMG, "    heights.resize(image.samples.size());\n    for (size_t i = 0; i < image.samples.size(); ++i) heights[i] = HeightOf(image.samples[i], image.maxSample, heightScale);\n", "    heights.resize(image.samples.size());\n", "ToHeights: no height is converted"),
    # DecodeRaw16
    ("S11", IMG, "    out = HeightmapImage{};\n    if (!sizeIsAcceptable(width, depth, error)) return false;\n    const uint64_t expected", "    if (!sizeIsAcceptable(width, depth, error)) return false;\n    const uint64_t expected", "DecodeRaw16: the output is not reset on entry"),
    ("S12", IMG, "    if (!sizeIsAcceptable(width, depth, error)) return false;\n    const uint64_t expected", "    const uint64_t expected", "DecodeRaw16: the size claim is not checked"),
    ("S13", IMG, "    out.width = width;\n    out.depth = depth;\n    out.maxSample = 65535;\n    out.samples.resize(static_cast<size_t>(width) * depth);", "    out.maxSample = 65535;\n    out.samples.resize(static_cast<size_t>(width) * depth);", "DecodeRaw16: width and depth are not set"),
    ("S14", IMG, "    out.maxSample = 65535;\n    out.samples.resize(static_cast<size_t>(width) * depth);", "    out.samples.resize(static_cast<size_t>(width) * depth);", "DecodeRaw16: white is not set"),
    ("S15", IMG, "    out.contentHash = ContentHash(out);\n    return true;\n}\n\nbool Heightmap::DecodePng", "    return true;\n}\n\nbool Heightmap::DecodePng", "DecodeRaw16: the content hash is not computed"),
    ('S16', IMG, '    if (const uint32_t side = Heightmap::InferSquareSide(size); side != 0) error += " (it would be " + std::to_string(side) + " x " + std::to_string(side) + ")";\n', '',
     "rawLengthSentence: the hint of the square it would be (DecodeRaw16's sentence and Load's)"),
    # InferSquareSide
    ("S17", IMG, "    while (side * side > samples) --side;\n", "", "InferSquareSide: the correction down (the double's sqrt is exact below 2^53, so EQUIVALENT)"),
    ("S18", IMG, "    while ((side + 1) * (side + 1) <= samples) ++side;\n", "", "InferSquareSide: the correction up (EQUIVALENT for the same reason)"),
    ("S19", IMG, "    if (side * side != samples || side < 2 || side > TerrainGenerator::kMaxHeightfieldSide) return 0;\n", "", "InferSquareSide: a rectangle names a side"),
    ("S20", IMG, "    const uint64_t samples = fileBytes / 2;\n    if (samples < 4 || samples > TerrainGenerator::kMaxHeightfieldCells) return 0;\n", "    const uint64_t samples = fileBytes / 2;\n", "InferSquareSide: the range of samples"),
    # Bake
    ("S21", SYS, "    out.clear();\n    if (report != nullptr) *report = BakeReport{};\n", "    if (report != nullptr) *report = BakeReport{};\n", "Bake: the output is not cleared on entry"),
    ("S22", SYS, "    if (report != nullptr) *report = BakeReport{};\n    if (!field.valid()) return false;\n", "    if (report != nullptr) *report = BakeReport{};\n", "Bake: an invalid grid is baked"),
    ("S23", SYS, "            report->tooLarge = true;\n", "", "Bake: a grid over the cap is not marked too large"),
    ("S24", SYS, "            report->why = why.str();\n", "", "Bake: the refusal has no sentence"),
    ("S25", SYS, "    out.vertices.resize(static_cast<size_t>(vertexCount));\n", "", "Bake: the vertices are not sized"),
    ("S26", SYS, "            vertex.color = glm::vec3(1.0f);\n", "", "Bake: the colour is left zero (black)"),
    ("S27", SYS, "            vertex.texCoord = glm::vec2(static_cast<float>(x) / static_cast<float>(width - 1), static_cast<float>(z) / static_cast<float>(depth - 1));\n", "", "Bake: no texture coordinate"),
    ("S28", SYS, "            out.vertices[static_cast<size_t>(z) * width + x] = vertex;\n", "", "Bake: the vertex is not stored"),
    ("S29", SYS, "    out.indices.resize(static_cast<size_t>(quadsX) * quadsZ * 6);\n", "", "Bake: the indices are not sized"),
    ("S30", SYS, "            out.indices[at++] = topLeft;\n", "            (void)topLeft; ++at;\n", "Bake: the first index of a quad is left zero"),
    ("S31", SYS, "    out.computeTangents();\n", "", "Bake: the tangents are not computed"),
    ("S32", SYS, "        report->vertices = static_cast<uint32_t>(vertexCount);\n", "", "Bake: the report holds no vertex count"),
    ("S33", SYS, "        report->triangles = static_cast<uint32_t>(out.indices.size() / 3);\n", "", "Bake: the report holds no triangle count"),
    ("S34", SYS, "        const uint32_t z0 = z > 0 ? z - 1 : 0;\n", "        const uint32_t z0 = z;\n", "Bake: a vertex's z neighbour below is itself (half the slope)"),
    # ChangeKey, MeshKey, warning
    ("S35", SYS, "    mix(collider.sourcePath.data(), collider.sourcePath.size());\n", "", "ChangeKey: the path is not mixed in"),
    ("S36", SYS, "        mix(&collider.width, sizeof(collider.width));\n", "", "ChangeKey: a raw file's / the procedural Width is not mixed in"),
    ("S37", SYS, "        mix(&collider.depth, sizeof(collider.depth));\n", "", "ChangeKey: a raw file's / the procedural Depth is not mixed in"),
    ("S38", SYS, "        const unsigned char ok = digest.ok ? 1 : 0;\n        mix(&ok, 1);\n", "", "ChangeKey: whether the file decoded is not mixed in"),
    ("S39", SYS, "    return hash == 0 ? 1 : hash;\n}\n\nstd::string HeightmapTerrainSystem::MeshKey", "    return hash;\n}\n\nstd::string HeightmapTerrainSystem::MeshKey", "ChangeKey: zero is not remapped (EQUIVALENT: one in 2^64)"),
    ("S40", SYS, "    if (!(largest > 0.0f) || !std::isfinite(largest) || !std::isfinite(smallest)) return {};\n", "", "NonUniformScaleWarning: a zero or non-finite scale is described"),
    # Sync (header)
    ("S41", SYSH, "    if (state == nullptr) state = &registry.ctx().template emplace<HeightmapMeshState>();\n", "", "Sync: the state is never made (first sight of a terrain would dereference null: caught by a crash)"),
    ("S42", SYSH, "    const bool anyInactive = Activation::Any(registry);\n", "    const bool anyInactive = false;\n", "Sync: switched-off entities are never looked for"),
    ("S43", SYSH, "                renderable->meshID = kNoMesh;\n                renderable->resourceSignature = 0;\n", "                renderable->resourceSignature = 0;\n", "Sync: a terrain that left keeps its mesh id"),
    ("S44", SYSH, "                renderable->resourceSignature = 0;\n", "", "Sync: a terrain that left keeps its resource signature (the resolve loop does not look again)"),
    ("S45", SYSH, "        it = state->entries.erase(it);\n    }", "        ++it;\n    }", "Sync: an entity that stopped being a terrain is never forgotten"),
    ("S46", SYSH, "            renderable.meshID = kNoMesh;\n            continue;\n        }\n\n        if (firstSight)", "            continue;\n        }\n\n        if (firstSight)", "Sync: a terrain with no collider keeps whatever mesh id it had"),
    ("S47", SYSH, "                entry.said = true;\n", "", "Sync: the missing collider is said on every frame"),
    ("S48", SYSH, "            meshes.Replace(existing, data);\n            entry.meshID = existing;\n", "            entry.meshID = existing;\n", "Sync: a changed terrain's mesh is not replaced"),
    ("S49", SYSH, "            renderable.localBoundsMin = blank.localBoundsMin;\n            renderable.localBoundsMax = blank.localBoundsMax;\n", "", "Sync: a refused terrain keeps the bounds of the last good one"),
    ("S50", SYSH, "        renderable.meshID = entry.meshID;\n        entry.key = key;\n", "        renderable.meshID = entry.meshID;\n", "Sync: the key is never remembered (the terrain is baked again every frame)"),
    ("S51", SYSH, "        renderable.meshID = entry.meshID;\n        entry.key = key;\n", "        entry.key = key;\n", "Sync: the renderable is not handed the new mesh"),
    # the cache and the editor's pure helpers
    ('S52', CACHE, '    if (scaleOk && thicknessOk) {\n        // A collider that is fine again may be broken again later, and say so again then.\n', '    if (true) {\n        // A collider that is fine again may be broken again later, and say so again then.\n',
     'CheckNumbers: a NaN scale or thickness reaches the key'),
    ('S53', CACHE, '    if (!source.image.valid()) {\n        field = Heightfield{};\n        return false;\n    }\n', '',
     'buildInto: a picture that failed to decode is converted'),
    ('S54', CACHE, '        field = Heightfield{};\n        return false;\n    }\n    ++m_fieldBuilds;\n    return true;\n}\n\nconst Heightfield* HeightfieldCache::Get', '        return false;\n    }\n    ++m_fieldBuilds;\n    return true;\n}\n\nconst Heightfield* HeightfieldCache::Get',
     'buildInto: a grid Build refused is not reset (an invalid field would be kept as a cached success if Build had half-filled it)'),
    ("S55", CACHE, "    ++m_generation;\n", "", "Trim: the generation never advances (a picture is never let go)"),
    ("S56", SYS, "        collider.width = side;\n        collider.depth = side;\n        adoption.inferred = true;\n", "        adoption.inferred = true;\n", "AdoptSource: a raw square's size is not set"),
    ("S57", SYS, "        adoption.inferred = true;\n", "", "AdoptSource: the inference is not reported"),
    ('S58', SYS, '    summary.contentHash = digest.contentHash;\n', '',
     'Summarize: the content hash is not read'),
    ('S59', SYS, '    summary.width = digest.width;\n    summary.depth = digest.depth;\n', '',
     "Summarize: a decoded file's size is not read"),
    # ---- the review pass ----
    ('S60', IMG, '        if (w <= 0 || h <= 0) return 0;\n', '',
     'pngScanlineBytes: a pass with no pixels counts a row of nothing'),
    ('S61', IMG, '    if (!interlaced) return picture(width, height);\n', '    (void)interlaced;\n',
     'pngScanlineBytes: a picture that is not interlaced is counted as seven passes'),
    ('S62', IMG, '        total += picture(', '        (void)picture(',
     'pngScanlineBytes: the passes are not added up'),
    ('S63', IMG, '    const int64_t bitsPerPixel = kComponents[colorType % 7] * bitDepth;\n', '    const int64_t bitsPerPixel = bitDepth + 0 * kComponents[colorType % 7];\n',
     'pngScanlineBytes: the components of a pixel are not counted'),
    ('S64', CACHE, "    if (!CheckNumbers(collider)) return nullptr;\n\n    // The grid's own size", "    // The grid's own size",
     'Get: the numbers are not checked before the key is made'),
    ('S65', CACHE, '    if (!CheckNumbers(collider)) return nullptr;\n\n    const KeyView view', '    const KeyView view',
     'Read: the numbers are not checked before the key is made'),
    ('S66', CACHE, '    ++m_generation;\n\n    // Over either bound', '\n    // Over either bound',
     'Trim: the generation never advances (a grid is never old)'),
    ('S67', CACHE, '    ++m_fieldBuilds;\n    return true;\n}\n\nconst Heightfield* HeightfieldCache::Get', '    return true;\n}\n\nconst Heightfield* HeightfieldCache::Get',
     'buildInto: a grid made from a file is not counted'),
    ('S68', CACHE, '        ++m_fieldBuilds;\n        return true;\n    }\n\n    const Image& source', '        return true;\n    }\n\n    const Image& source',
     'buildInto: a procedural grid is not counted'),
]

# test_device is not here: it needs a Vulkan device and takes minutes; the mutants of Sync are held by test_heightmap's own fake Meshes and, for the
# renderer's hook, by the one device case the README names.
SUITES = [("test_heightmap", 120), ("test_heightfield", 60), ("test_determinism", 60), ("test_serialize", 60), ("test_assetwatcher", 60),
          ("test_undo", 60), ("test_replay", 120)]


def run(cmd, cwd=None, timeout=None, shell=False):
    return subprocess.run(cmd, cwd=cwd, shell=shell, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=timeout)


def strip_command(text, repo, scratch, header_mode):
    words = shlex.split(text)
    kept = []
    skip = 0
    for word in words:
        if skip:
            skip -= 1
            continue
        if word in ("-MD",):
            continue
        if word in ("-MT", "-MF", "-o", "-c"):
            skip = 1
            continue
        if header_mode and word == "-I" + os.path.join(repo, "src"):
            word = "-I" + os.path.join(scratch, "src")
        kept.append(word)
    return kept


def compile_command(build, repo, source_rel, scratch, out_obj, header_mode):
    """The real build's command for one translation unit, retargeted at the scratch copy and an object of our own."""
    if header_mode:
        # A mutated header: recompile the suite's own translation unit against the scratch copy of src/.
        obj = "tests/CMakeFiles/test_heightmap.dir/test_heightmap.cpp.o"
        source = os.path.join(scratch, "tests/test_heightmap.cpp")
    else:
        obj = "CMakeFiles/SupersonicCore.dir/%s.o" % source_rel
        source = os.path.join(scratch, source_rel)
    text = run(["ninja", "-t", "commands", obj], cwd=build).stdout.strip().splitlines()[-1]
    return strip_command(text, repo, scratch, header_mode) + ["-o", out_obj, "-c", source]


def link_command(build, test, mutated_obj, out, replace_own_object):
    commands = run(["ninja", "-t", "commands", "tests/" + test], cwd=build).stdout.strip().splitlines()
    link = [line for line in commands if line.startswith(": && /usr/bin/c++") and "tests/" + test + " " in line][-1]
    words = shlex.split(link.replace(": && ", "", 1).replace(" && :", ""))
    out_words = []
    inserted = False
    i = 0
    while i < len(words):
        if words[i] == "-o":
            out_words += ["-o", out]
            i += 2
            continue
        if replace_own_object and words[i].endswith("test_heightmap.dir/test_heightmap.cpp.o") and test == "test_heightmap":
            out_words.append(mutated_obj)
            inserted = True
            i += 1
            continue
        if not replace_own_object and not inserted and words[i].endswith("libSupersonicCore.a"):
            out_words.append(mutated_obj)
            inserted = True
        out_words.append(words[i])
        i += 1
    return out_words


def first_failure(output):
    lines = output.splitlines()
    for i, line in enumerate(lines):
        if line.strip().startswith("FAIL "):
            detail = lines[i + 1].strip() if i + 1 < len(lines) else ""
            return "%s | %s" % (line.strip().replace(os.getcwd() + "/", ""), detail)
    return ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--build", required=True)
    ap.add_argument("--scratch", required=True)
    ap.add_argument("--only", default="")
    ap.add_argument("--patches", default="")
    ap.add_argument("--work", default="/tmp/s25-mutant-work")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--sweep", action="store_true", help="run the statement-deletion sweep (S01...) instead of the mutants")
    args = ap.parse_args()
    table = SWEEP if args.sweep else MUTANTS
    if args.list:
        for ident, f, old, new, what in table:
            print("%s  %s  %s" % (ident, f, what))
        return 0

    repo = os.path.abspath(args.repo)
    build = os.path.join(repo, args.build)
    os.makedirs(args.work, exist_ok=True)
    only = set(x for x in args.only.split(",") if x)
    results = []
    for ident, rel, old, new, what in table:
        if only and ident not in only:
            continue
        path = os.path.join(args.scratch, rel)
        original = open(path).read()
        if original.count(old) != 1:
            print("%s: the text to replace occurs %d times, not once" % (ident, original.count(old)))
            results.append((ident, what, "BAD PATTERN", ""))
            continue
        mutated = original.replace(old, new)
        diff = "".join(difflib.unified_diff(original.splitlines(True), mutated.splitlines(True), "a/" + rel, "b/" + rel))
        if args.patches:
            os.makedirs(args.patches, exist_ok=True)
            open(os.path.join(args.patches, ident + ".patch"), "w").write(diff)
        open(path, "w").write(mutated)
        header_mode = rel in HEADERS
        try:
            obj = os.path.join(args.work, ident + ".o")
            cc = run(compile_command(build, repo, rel, args.scratch, obj, header_mode), cwd=build)
            if cc.returncode != 0:
                print("%s: DID NOT COMPILE (%s)\n%s" % (ident, what, cc.stdout[-1200:]))
                results.append((ident, what, "did not compile", ""))
                continue
            verdicts = []
            caught_any = False
            first = ""
            for suite, limit in SUITES:
                if header_mode and suite != "test_heightmap":
                    continue   # only the suite's own object holds the mutated template; the others link the real one
                exe = os.path.join(args.work, "%s_%s" % (ident, suite))
                ld = run(link_command(build, suite, obj, exe, header_mode), cwd=build)
                if ld.returncode != 0:
                    verdicts.append("%s: LINK FAILED %s" % (suite, ld.stdout[-300:]))
                    continue
                try:
                    r = run([exe], cwd=repo, timeout=limit)
                    code, text = r.returncode, r.stdout
                except subprocess.TimeoutExpired:
                    code, text = 124, "FAIL timeout"
                os.remove(exe)
                m = re.search(r"%s: (\d+) checks, (\d+) failures" % suite, text)
                if code != 0:
                    caught_any = True
                    count = m.group(2) if m else ("timeout" if code == 124 else "exit %d" % code)
                    verdicts.append("%s: caught (%s)" % (suite, count))
                    if not first:
                        first = first_failure(text) or ("exit %d" % code)
                else:
                    verdicts.append("%s: passes" % suite)
            status = "caught" if caught_any else "SURVIVED"
            print("%s %-8s %s\n      %s\n      first: %s" % (ident, status, what, "; ".join(verdicts), first))
            sys.stdout.flush()
            results.append((ident, what, status, "; ".join(verdicts) + (" | first: " + first if first else "")))
            os.remove(obj)
        finally:
            open(path, "w").write(original)
    survived = [r for r in results if r[2] != "caught"]
    print("\n%d mutants run, %d caught, %d not caught: %s" % (len(results), len(results) - len(survived), len(survived), ", ".join(r[0] for r in survived)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
