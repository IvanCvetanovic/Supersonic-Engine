# S25 mutation pass and statement sweep

Measured 21 December 2026 (the first 66 mutants and 59 deletions, at the commit that carried this folder then) and again on 22 December 2026 for the review pass (all 90 mutants and all 68 deletions, at the commit that carries this folder now: the tests the pass added are in it), GCC 13.3, Release with `-DSUPERSONIC_WERROR=ON`. The seven suites
that hold the heightmap terrain are `test_heightmap` (the decoder, the cache, the hash fold, the mesh, the sync, the inspector's decisions and a headless frame of it),
`test_heightfield` (the pinned procedural heights and `Build`'s refusals), `test_determinism` (the procedural terrain's body trails and the heights folded into a hash),
`test_serialize`, `test_assetwatcher`, `test_undo` and `test_replay` (the codec, the reload owner, undo and a recording). A mutant is **caught** when at least one of them
fails (a failed check, a crash or a timeout) and **not caught** when all seven pass; the second is a finding, answered with a test or with the reason the mutant cannot be
told from the original.

## How to run it

```bash
git worktree add --detach /tmp/w5-mut-s25 <the commit under test>          # a scratch worktree: the driver edits its sources and puts them back
python3 docs/planning/2026-12-21-s25-mutants/tools/run_mutants.py --repo . --build build-check/release --scratch /tmp/w5-mut-s25 --list
python3 docs/planning/2026-12-21-s25-mutants/tools/run_mutants.py --repo . --build build-check/release --scratch /tmp/w5-mut-s25 [--only M01,M05]
python3 docs/planning/2026-12-21-s25-mutants/tools/run_mutants.py --repo . --build build-check/release --scratch /tmp/w5-mut-s25 --sweep
git worktree remove --force /tmp/w5-mut-s25
```

The build tree must be a Release tree whose seven suites are built (the driver links their objects against the mutated object and does not rebuild them); copy the
checkout's `tests/test_heightmap.cpp` into the scratch worktree first when it has changed since the worktree was made, because a mutant in the header of the sync
(`HeightmapTerrainSystem.hpp`, a template) is found by recompiling that suite's own translation unit against the scratch copy of the header. One mutant is one textual
replacement that must match exactly once, so a mutant cannot silently apply to the wrong place or to nothing; the unified diff of each is in `patches/<id>.patch`; only
the mutated translation unit is compiled, with the real build's own flags (precompiled header and `-Werror` included, so a mutant that merely trips a warning is
not counted as caught: five patterns of the first run tripped one, `unused variable` or `unused parameter`, were rewritten to keep what they use, and are in the table
as caught or not caught by what they do). **Do not rebuild the build tree's test objects while it runs.** The whole pass takes about 17 minutes (90 mutants) and
about eight more (68 deletions) on a shared two-job box.

## The 90 mutants

Sixty-six defects chosen for what a bug in a heightmap terrain looks like in a game: the file's extension, the height of white, the content hash the replay stands on,
every refusal of the decoder, the vertices, the winding and the normals of the mesh, the cap, the sync's change key and its ownership of a mesh, the cache's key, its
failure memory and its budgets, the hash's fold, the codec's key and the reload owner, and the procedural heights of step 1. Eight were **not caught at first** and each
got a test (the table says which); five are **equivalent**: no input tells them from the original.

| Id | What it breaks | Result | Caught by (failing checks) | First failing check |
|---|---|---|---|---|
| M01 | FormatOfPath: a .raw file is not a heightmap | caught | test_heightmap (6) | `Heightmap::FormatOfPath("hills.RAW") == Heightmap::Format::Raw16` |
| M02 | FormatOfPath: the extension is case-sensitive (Terrain.PNG is not a heightmap) | caught | test_heightmap (7) | `Heightmap::FormatOfPath("hills.PNG") == Heightmap::Format::Png` |
| M03 | FormatOfPath: a dot in a folder name is taken for the extension (maps.v2/hills) | equivalent (see below) | none |  |
| M04 | ContentHash: white is not hashed (an 8-bit and a 16-bit picture of the same numbers hash alike) | caught | test_heightmap (6) | `ramp.contentHash == kRamp16Hash` |
| M05 | ContentHash: the high byte of a sample is not hashed | caught | test_heightmap (6) | `ramp.contentHash == kRamp16Hash` |
| M06 | ContentHash: the depth is not hashed (a 3 x 4 and a 3 x 2 of the same twelve numbers...) | caught | test_heightmap (5) | `ramp.contentHash == kRamp16Hash` |
| M07 | ContentHash: zero is not remapped to one (reaching zero is one in 2^64, so this should be EQUIVALENT) | equivalent (see below) | none |  |
| M08 | HeightOf: white is 65535 for an 8-bit picture too (a 255 is nearly black) | caught | test_heightmap (2) | `bitsOf(Heightmap::HeightOf(255, image.maxSample, 3.7f)) == bitsOf(3.7f)` |
| M09 | HeightOf: the conversion in float (rounds three times, not once: last-bit differences on some samples) | caught | test_heightmap (2) | `wrong == 0` |
| M10 | ToHeights: a NaN height scale reaches the grid | caught | test_heightmap (3) | `!Heightmap::ToHeights(ramp, bad, heights, error) && heights.empty() && contains(error, ...` |
| M11 | DecodeRaw16: the samples are read big-endian | caught | test_heightmap (12) | `raw.samples == ramp.samples && raw.maxSample == 65535u` |
| M12 | DecodeRaw16: a file LONGER than 2 x Width x Depth is accepted (read as the top-left corner of a bigger map) | caught | test_heightmap (5) | `!Heightmap::DecodeRaw16(bytes.data(), bytes.size(), 512, 512, image, error)` |
| M13 | DecodeRaw16: white is 65536 (the whitest sample is not the height scale) | caught | test_heightmap (10) | `raw.samples == ramp.samples && raw.maxSample == 65535u` |
| M14 | DecodePng: a colour picture is accepted and averaged to gray | caught | test_heightmap (4) | `!Heightmap::DecodePng(rgb.data(), rgb.size(), image, error) && contains(error, "colour"...` |
| M15 | DecodePng: the 16-bit decode is not checked against the header (a lying header; should be EQUIVALENT for a file stb reads, since stb gives both from one header) | equivalent (see below) | none |  |
| M16 | sizeIsAcceptable: the cell cap is exclusive (the largest grid the solver builds is refused) | caught | test_heightmap (2) | `!Heightmap::DecodePng(atLimit.data(), atLimit.size(), image, error) && !contains(error,...` |
| M17 | InferSquareSide: an odd length is read as the even one below it | caught | test_heightmap (1) | `Heightmap::InferSquareSide(2ull * 5 * 5 + 1) == 0u && Heightmap::InferSquareSide(2ull *...` |
| M18 | InferSquareSide: a file of up to twice the cell cap still names its side (the cell cap is the only bound the side cap does not already give) | caught | test_heightmap (1) | `Heightmap::InferSquareSide(2ull * 8193 * 8193) == 0u` |
| M19 | readWholeFile: the byte limit is exclusive (a file exactly at the limit is refused) | caught | test_heightmap (1) | `Heightmap::Load((folder / "m.r16").string(), 3, 2, raw, error, 12)` |
| M20 | readWholeFile: an empty file is handed to the decoder (and refused there with another sentence) | first NOT caught, caught after the test added | test_heightmap (1) | `!Heightmap::Load((folder / "empty.png").string(), 0, 0, png, error) && contains(error, ...` |
| M21 | Load: the two decoders are swapped | caught | test_heightmap (217) | `Heightmap::Load(kRamp16Png, 0, 0, ramp, error)` |
| M22 | Bake: the vertex cap is exclusive (1025 x 1025 is refused at exactly 1,050,625) | caught | test_heightmap (3) | `HeightmapTerrainSystem::Bake(field, mesh, 1089, &report) && mesh.vertices.size() == 1089u` |
| M23 | Bake: the normal leans down the slope (a lit hill is lit from below) | caught | test_heightmap (4) | `upNormals` |
| M24 | Bake: an edge vertex's slope is divided by two cells but spans one | caught | test_heightmap (2) | `upNormals` |
| M25 | Bake: the texture coordinate never reaches 1 along x | caught | test_heightmap (2) | `uv(0, 0) == glm::vec2(0.0f, 0.0f) && uv(4, 0) == glm::vec2(1.0f, 0.0f) && uv(0, 3) == g...` |
| M26 | Bake: the second triangle of a quad is wound the other way (half the terrain is back-face culled) | caught | test_heightmap (4) | `std::equal(firstCell.begin(), firstCell.end(), mesh.indices.begin())` |
| M27 | Bake: the vertex is at its grid index, not where the collider centres it (the surface and the solid disagree by half the map) | caught | test_heightmap (3) | `samePositions` |
| M28 | Bake: the bounds are never computed (the mesh is culled by an empty box) | caught | test_heightmap (1) | `mesh.boundsMin == lo && mesh.boundsMax == hi` |
| M29 | ChangeKey: the cap is not in the key (raising HeightmapMeshSettings::maxVertices never rebakes a refused map) | caught | test_heightmap (6) | `HeightmapTerrainSystem::ChangeKey(registry, collider, cap - 1) != base` |
| M30 | ChangeKey: the file's content is not in the key (a hot-reloaded file keeps its old mesh) | caught | test_heightmap (2) | `HeightmapTerrainSystem::ChangeKey(registry, collider, cap) != base` |
| M31 | ChangeKey: the height scale is not in the key (a slider moves the solid and not the surface) | caught | test_heightmap (4) | `meshes.calls.size() == size_t{200}` |
| M32 | ChangeKey: a PNG's rebake follows the Width and Depth it ignores (a mesh rebaked, re-uploaded and flashed for nothing) | caught | test_heightmap (1) | `HeightmapTerrainSystem::ChangeKey(registry, png, cap) == pngKey` |
| M33 | MeshKey: every terrain shares one mesh slot (two terrains draw the last one baked) | first NOT caught, caught after the test added | test_heightmap (3) | `HeightmapTerrainSystem::MeshKey(first) != HeightmapTerrainSystem::MeshKey(second)` |
| M34 | NonUniformScaleWarning: a 9 percent difference between axes is called uniform | first NOT caught, caught after the test added | test_heightmap (2) | `!HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(1.0f, 1.0f, 1.05f)).empty()` |
| M35 | NonUniformScaleWarning: a mirrored scale (-2, 2, 2) is called non-uniform (the sign is not a size) | caught | test_heightmap (1) | `HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(-3.0f, 3.0f, 3.0f)).empty()` |
| M36 | AdoptSource: the note for an unreadable file and the one for a file that is not a square swap their cases | caught | test_heightmap (1) | `rect.note.find("2400") != std::string::npos` |
| M37 | AdoptSource: dropping a PNG changes the collider's Width (its own size is the picture's; the author's number is theirs) | caught | test_heightmap (1) | `png.accepted && !png.inferred && collider.sourcePath == "assets/heightmaps/ridge.png" &...` |
| M38 | Sync: a switched-off terrain is baked and drawn | caught | test_heightmap (3) | `meshes.calls.size() == size_t{2} && registry.get<RenderableComponent>(a).meshID != kNoM...` |
| M39 | Sync: a renderable that was removed and added again is not handed its mesh (the key did not change) | caught | test_heightmap (1) | `registry.get<RenderableComponent>(entity).meshID == 7u` |
| M40 | Sync: a changed terrain is uploaded as a new mesh every time (the registry never recycles an id) | caught | test_heightmap (5) | `meshes.calls.size() == size_t{2} && meshes.call(1) == "replace 7 48 70"` |
| M41 | Sync: a grid that bakes to nothing keeps its OLD mesh id (a refused terrain still draws the last good one) | first NOT caught, caught after the test added | test_heightmap (1) | `registry.get<RenderableComponent>(entity).meshID == kNoMeshId` |
| M42 | Sync: a terrain that left hands back whatever mesh its renderable holds now, not the terrain's own | caught | test_heightmap (1) | `registry.get<RenderableComponent>(moved).meshID == 3u && registry.get<RenderableCompone...` |
| M43 | Sync: with no terrain left the walk goes on (should be EQUIVALENT: the loop owns nothing) | equivalent (see below) | none |  |
| M44 | Sync: a refusal is said once EVER and not once per change (a fixed map says nothing when it breaks again) | first NOT caught, caught after the test added | test_heightmap (1) | `loggedCount(Log::Level::Error, "HeightmapTerrain", "no HeightfieldCollider") == 2` |
| M45 | Sync: the non-uniform scale is warned about on every frame after the first | caught | test_heightmap (1) | `loggedCount(Log::Level::Warning, "HeightmapTerrain", "largest (8)") == 1` |
| M46 | Sync: the last terrain to leave is not handed back (the step-4 defect the real renderer's test found) | caught | test_heightmap (3) | `syncEntries(registry) == size_t{0}` |
| M47 | imageOf: decodes are not counted (the suites' proof that a file is read once) | caught | test_heightmap (20) | `cache.ImageDecodes() == size_t{1}` |
| M48 | imageOf: a picture's last use is not recorded (Trim drops the ones in use past eight files) | caught | test_heightmap (4) | `cache.ImageCount() == 10` |
| M49 | Invalidate: the picture stays (only the grids go), so the next Get rebuilds from the OLD pixels | caught | test_heightmap (13) | `cache.Invalidate(path) == size_t{2}` |
| M50 | Invalidate: the grids stay (only the picture goes), so the solver keeps colliding the old surface | caught | test_heightmap (5) | `cache.Invalidate(path) == size_t{2}` |
| M51 | Get: a PNG's grid is keyed by the collider's ignored Width and Depth (one grid per number, and a rebake for nothing) | caught | test_heightmap (2) | `cache.Get(elsewhere) == ramp` |
| M52 | shapeOf: a PNG is keyed by the collider's size too (one picture decoded once per authored Width) | caught | test_heightmap (8) | `cache.Get(elsewhere) == ramp` |
| M53 | DigestOf: the digest never says a file is named | first NOT caught, caught after the test added | test_heightmap (3) | `decoded.sourced && decoded.ok && decoded.contentHash == image.contentHash && decoded.co...` |
| M54 | DigestOf: a file that failed to decode reads as ok with the hash zero | first NOT caught, caught after the test added | test_heightmap (5) | `wrongSize.state == HeightmapTerrainSystem::SourceSummary::State::Failed && wrongSize.co...` |
| M55 | Trim: pictures are let go at eight and not above eight | first NOT caught, caught after the test added | test_heightmap (1) | `cache.ImageCount() == HeightfieldCache::kMaxImages` |
| M56 | Trim: the byte bound on the grids is gone (thirty 2049 x 2049 grids are half a gigabyte) | caught | test_heightmap (1) | `fresh.FieldCount() == 1 && fresh.FieldBytes() == perGrid` |
| M57 | StateHash: whether the file could be read is not folded (a replay with no file agrees with the recording that had one if the hash were zero) | equivalent (see below) | none |  |
| M58 | StateHash: the file's content is not folded (another map of the same size hashes alike) | caught | test_heightmap (4) | `hashOfAWorldWithATerrainOn(b, 4, 4) != hashA` |
| M59 | StateHash: a procedural terrain is folded as a source that failed (every hash of a world with a terrain moves) | caught | test_determinism (20) | `trail[i] == kTerrainTrail[i]` |
| M60 | codec: the Source of a collider is not read back | caught | test_heightmap (2) | `back.sourcePath == source` |
| M61 | codec: the Source of a collider is not written | caught | test_heightmap (3) | `text.find("\"Source\": \"" + source + "\"") != std::string::npos` |
| M62 | codec: a sourced collider writes a Depth of 64 (a raw file that is not square is read back wrong and refused) | caught | test_heightmap (1) | `back.width == 8u && back.depth == 6u && back.heightScale == 12.5f && back.thickness == ...` |
| M63 | AssetReload: a changed heightmap file is not announced to the cache's owner | caught | test_assetwatcher (14) | `targets.calls == expected` |
| M64 | SampleHeight: a scale that is not the author's by one part in ten million (the pinned trails and the mesh/collider agreement) | caught | test_heightfield (7) | `wrong == 0` |
| M65 | SampleHeight: back to libm (the move step 1 made; may be EQUIVALENT on this libm, which is the point of pinning the table) | caught | test_heightfield (6) | `wrong == 0` |
| M66 | Heightfield::Build: a height that is not finite reaches the grid (step 1's refusal) | caught | test_heightfield (20) | `!field.Build(4, 4, 4.0f, heights)` |
| M67 | Trim: every grid goes once over the bound (the old drop-all: a working set over the budget is rebuilt on every step) | caught | test_heightmap (6) | `sliding.FieldCount() == 1` |
| M68 | Trim: the grids the last step asked for go too (off by one generation) | caught | test_heightmap (6) | `sliding.FieldCount() == 1` |
| M69 | Get: a hit does not stamp the grid (a grid asked for every step looks unused and is dropped over the bound) | caught | test_heightmap (4) | `many.FieldCount() == 40 && many.FieldBuilds() == 40` |
| M70 | Get: a grid just made is not stamped (it is dropped at the next Trim even though it was asked for) | caught | test_heightmap (6) | `sliding.FieldCount() == 1` |
| M71 | Read: keeps what it makes (an edit-mode drag grows the cache again) | caught | test_heightmap (7) | `cache.FieldCount() == 0 && cache.FieldBytes() == 0 && cache.FieldBuilds() == 1` |
| M72 | Summarize: builds a grid on every frame the inspector is drawn (and keeps it) | caught | test_heightmap (3) | `mostGrids < HeightfieldCache::kMaxFields && cache.FieldBytes() <= HeightfieldCache::kMa...` |
| M73 | Sync: asks with Get, which keeps what it reads (an edit-mode drag grows the cache again) | caught | test_heightmap (1) | `mostGrids < HeightfieldCache::kMaxFields && cache.FieldBytes() <= HeightfieldCache::kMa...` |
| M74 | CheckNumbers: a NaN scale is said on every step | caught | test_heightmap (5) | `loggedCount(Log::Level::Error, "HeightfieldCache", "ramp16.png") == 1 && loggedCount(Lo...` |
| M75 | CheckNumbers: a number that was fixed and breaks again is not said again | caught | test_heightmap (1) | `loggedCount(Log::Level::Error, "HeightfieldCache", "Height Scale is not a finite number...` |
| M76 | CheckNumbers: a procedural terrain with a NaN scale says it, with no file's name | caught | test_heightmap (1) | `cache.Get(hills) == nullptr && Log::Snapshot().empty()` |
| M77 | Load: a raw file's length is not checked before it is read (a 200 MB file is read to say it is not 8 x 8) | caught | test_heightmap (2) | `Heightmap::BytesRead() == before` |
| M78 | Load: the size the collider claims is not held to the caps before the file is read | caught | test_heightmap (2) | `!Heightmap::Load(square.generic_string(), 40000, 2, image, error) && contains(error, "l...` |
| M79 | DecodePng: no slack (a file with a few zeros after its pixel data, which stb reads, is refused) | caught | test_heightmap (14) | `Heightmap::DecodePng(atSlack.data(), atSlack.size(), image, error)` |
| M80 | DecodePng: the slack is four times the picture (a bomb of a few times the picture's size gets through) | caught | test_heightmap (3) | `!Heightmap::DecodePng(overSlack.data(), overSlack.size(), image, error) && !image.valid...` |
| M81 | pngScanlineBytes: an Adam7 pass's width is rounded down, not up | caught | test_heightmap (5) | `Heightmap::DecodePng(atSlack.data(), atSlack.size(), image, error)` |
| M82 | pngScanlineBytes: the filter byte of every row is not counted | caught | test_heightmap (14) | `Heightmap::DecodePng(atSlack.data(), atSlack.size(), image, error)` |
| M83 | pngScanlineBytes: a row of low-bit pixels is not rounded up to a whole byte | caught | test_heightmap (2) | `Heightmap::DecodePng(atSlack.data(), atSlack.size(), image, error)` |
| M84 | DecodePng: a stream too short for the picture is not refused from the sizes (the claim is allocated and inflated first) | caught | test_heightmap (1) | `!Heightmap::DecodePng(promise.data(), promise.size(), image, error) && contains(error, ...` |
| M85 | DecodePng: a stream that inflates to less than the picture is left to stb to refuse (a refusal either way: the sentence differs) | first NOT caught, caught after the test added | test_heightmap (14) | `!Heightmap::DecodePng(oneShort.data(), oneShort.size(), image, error) && !image.valid()...` |
| M86 | walkPng: only the first IDAT chunk is the stream (a picture in several chunks is cut short) | caught | test_heightmap (1) | `Heightmap::DecodePng(honest.data(), honest.size(), image, error) && image.width == 1025...` |
| M87 | walkPng: IEND does not end the walk (what follows it is read as chunks) | caught | test_heightmap (141) | `Heightmap::Load(kRamp16Png, 0, 0, ramp, error)` |
| M88 | walkPng: an iPhone PNG is not recognised by its first chunk | caught | test_heightmap (1) | `!Heightmap::DecodePng(phone.data(), phone.size(), image, error) && contains(error, "CgBI")` |
| M89 | readWholeFile: the bytes read are not counted (the suites' proof that a refused file was not read) | caught | test_heightmap (2) | `Heightmap::BytesRead() - beforeGood == 108u` |
| M90 | DigestOf: the picture's size is not reported (the inspector shows 0 x 0) | caught | test_heightmap (5) | `png.state == HeightmapTerrainSystem::SourceSummary::State::Decoded && png.width == 8u &...` |

### Not caught at first, and the test each got

| Id | What the first run showed | The test, in `tests/test_heightmap.cpp` |
|---|---|---|
| M20 | The empty-file sentence was held by a check that looked for the word "empty" in an error that named a file called `empty.r16`: the sentence could be anything. The check now looks for `the file is empty` | `testLoadReadsAFileByItsExtensionAndSaysWhyWhenItCannot` (the check fixed) |
| M33 | Two terrains shared one mesh key and nothing failed: the suite had one terrain at a time | `testTwoTerrainsHaveTwoMeshesAndAnEditToOneReplacesOnlyItsOwn` |
| M34 | A scale of (1, 1, 1.05) was called uniform at a tolerance of 0.1: the warning's only check was a factor of eight | two checks on (1, 1, 1.05) and (2, 2, 2.01), which must warn |
| M41 | A terrain that had drawn and was then refused (a map that grew past the cap) kept its OLD mesh id and drew the last good mesh | `testATerrainThatDrewAndIsThenRefusedDrawsNothingAtAll` |
| M44 | A refusal was said once ever, and a map that was fixed and broke again said nothing the second time | `testAMissingColliderIsSaidAgainWhenItGoesMissingAgain` |
| M53 | `DigestOf` never said a file is named (the hash fold would have treated every sourced collider as procedural) | `testTheDigestSaysWhetherAFileIsNamedAndWhetherItDecoded` |
| M54 | `DigestOf` said a file that failed to decode was fine, with a zero hash | the same test |
| M55 | `Trim` let go of pictures at eight and not above eight: one picture short of the budget | `testExactlyTheCapOfPicturesIsKeptWhateverTheirAge` |
| M85 | (review pass) A PNG whose compressed stream inflated to FEWER bytes than its header describes was refused all the same, by stb, with another sentence: the check that gives the refusal its numbers could be deleted and every test still passed | the one-byte-short case of `testThePixelDataOfAPngIsHeldToWhatItsHeaderDescribes` now also requires the sentence to say `needs <N> bytes` with the independently computed N |

### Equivalent mutants, and why

- **M03** (a dot in a folder name read as the extension, `maps.v2/hills`): the check `dot < slash` in `FormatOfPath` is redundant with the extension comparison that follows it. A
  "extension" that contains a `/` can never equal `.png`, `.r16` or `.raw`, so with the check removed the same answer, `Unknown`, comes out of the next line. It is
  there to read as what it means.
- **M07** (`ContentHash` not mapping 0 to 1): the map is a guard against a hash that reaches exactly zero, which is one in 2^64 for an FNV-1a state over a
  picture, and zero is the digest's "no file" value. No picture a test or a person can write reaches it; the guard is documented and held by reading.
- **M15** (the 16-bit decode not checked against the header): `stbi_info_from_memory` and `stbi_load_16_from_memory` read the same header, so the size the decode
  returns can only differ from the header's if stb disagrees with itself; the re-check is the decoder's belt for a library update, and no input (a lying header
  included, which `test_heightmap` feeds it) reaches the branch.
- **M43** (`Sync`'s early return when no terrain is left): with no entity to own, the loop that follows owns nothing and removes nothing; the early return is a saving.
- **M57** (the status byte folded in `StateHash`): `ContentHash` is never zero for a decoded file (M07), and a file that did not decode has digest hash zero, so the
  byte is a function of the hash and a recording with a missing file and one with a present file cannot agree on the hash and differ on the byte.

## The statement sweep: 68 deletions

One statement at a time deleted (or the one expression neutralised where the function is one statement) from each PURE function whose bits a replay or a hash
depends on: `ContentHash`, `HeightOf` and `ToHeights`, the decoders' size and refusal statements, `InferSquareSide`, `Bake` (the vertex, the index, the normal, the uv,
the bounds), `ChangeKey`, the cache's `buildInto`, `Get`, `Read`, `Trim` and `CheckNumbers`, the PNG's scanline arithmetic (`pngScanlineBytes`, S60 to S63, added by the review pass), and the editor's pure decisions `AdoptSource` and `Summarize`. A deleted statement that changes nothing is either dead code or a statement whose job is held by another.

| Id | What it breaks | Result | Caught by (failing checks) | First failing check |
|---|---|---|---|---|
| S01 | ContentHash: the offset basis is zero | caught | test_heightmap (5) | `ramp.contentHash == kRamp16Hash` |
| S02 | ContentHash: no byte is mixed in | caught | test_heightmap (16) | `ramp.contentHash == kRamp16Hash` |
| S03 | ContentHash: no multiply | caught | test_heightmap (8) | `ramp.contentHash == kRamp16Hash` |
| S04 | ContentHash: a word is not hashed | caught | test_heightmap (8) | `ramp.contentHash == kRamp16Hash` |
| S05 | ContentHash: the width is not hashed | caught | test_heightmap (5) | `ramp.contentHash == kRamp16Hash` |
| S06 | ContentHash: the low byte of a sample is not hashed | caught | test_heightmap (10) | `ramp.contentHash == kRamp16Hash` |
| S07 | HeightOf: the one statement | caught | test_heightmap (10) | `field.VertexAt(7, 5).y > field.VertexAt(0, 0).y` |
| S08 | ToHeights: the output is not cleared on entry | caught | test_heightmap (3) | `!Heightmap::ToHeights(ramp, bad, heights, error) && heights.empty() && contains(error, ...` |
| S09 | ToHeights: an empty picture is converted | caught | test_heightmap (2) | `!Heightmap::ToHeights(empty, 1.0f, heights, error)` |
| S10 | ToHeights: no height is converted | caught | test_heightmap (20) | `bitsOf(east.y) == bitsOf(Heightmap::HeightOf(49000, 65535, 2.0f))` |
| S11 | DecodeRaw16: the output is not reset on entry | first NOT caught, caught after the test added | test_heightmap (2) | `!image.valid() && image.samples.empty() && image.contentHash == 0` |
| S12 | DecodeRaw16: the size claim is not checked | caught | test_heightmap (4) | `!Heightmap::DecodeRaw16(small.data(), small.size(), 1, 4, image, error) && contains(err...` |
| S13 | DecodeRaw16: width and depth are not set | caught | test_heightmap (147) | `raw.contentHash == ramp.contentHash` |
| S14 | DecodeRaw16: white is not set | caught | test_heightmap (147) | `raw.samples == ramp.samples && raw.maxSample == 65535u` |
| S15 | DecodeRaw16: the content hash is not computed | caught | test_heightmap (11) | `raw.contentHash == ramp.contentHash` |
| S16 | rawLengthSentence: the hint of the square it would be (DecodeRaw16's sentence and Load's) | caught | test_heightmap (2) | `contains(error, "513 x 513")` |
| S17 | InferSquareSide: the correction down (the double's sqrt is exact below 2^53, so EQUIVALENT) | equivalent (see below) | none |  |
| S18 | InferSquareSide: the correction up (EQUIVALENT for the same reason) | equivalent (see below) | none |  |
| S19 | InferSquareSide: a rectangle names a side | caught | test_heightmap (9) | `Heightmap::InferSquareSide(2ull * 3 * 4) == 0u && Heightmap::InferSquareSide(2ull * 4 *...` |
| S20 | InferSquareSide: the range of samples | caught | test_heightmap (1) | `Heightmap::InferSquareSide(2ull * 8193 * 8193) == 0u` |
| S21 | Bake: the output is not cleared on entry | caught | test_heightmap (1) | `mesh.vertices.empty() && mesh.indices.empty()` |
| S22 | Bake: an invalid grid is baked | caught | test_heightmap (exit -6) | `exit -6` |
| S23 | Bake: a grid over the cap is not marked too large | caught | test_heightmap (2) | `report.tooLarge && contains(report.why, "33 x 33") && contains(report.why, "1089 vertic...` |
| S24 | Bake: the refusal has no sentence | caught | test_heightmap (4) | `report.tooLarge && contains(report.why, "33 x 33") && contains(report.why, "1089 vertic...` |
| S25 | Bake: the vertices are not sized | caught | test_heightmap (exit -11) | `exit -11` |
| S26 | Bake: the colour is left zero (black) | caught | test_heightmap (1) | `white` |
| S27 | Bake: no texture coordinate | caught | test_heightmap (3) | `uv(0, 0) == glm::vec2(0.0f, 0.0f) && uv(4, 0) == glm::vec2(1.0f, 0.0f) && uv(0, 3) == g...` |
| S28 | Bake: the vertex is not stored | caught | test_heightmap (15) | `samePositions` |
| S29 | Bake: the indices are not sized | caught | test_heightmap (exit -11) | `exit -11` |
| S30 | Bake: the first index of a quad is left zero | caught | test_heightmap (2) | `std::equal(lastCell.begin(), lastCell.end(), mesh.indices.end() - 6)` |
| S31 | Bake: the tangents are not computed | first NOT caught, caught after the test added | test_heightmap (2) | `nearVec(tangent, glm::normalize(glm::vec3(1.0f, 2.0f, 0.0f)), 1e-4f)` |
| S32 | Bake: the report holds no vertex count | caught | test_heightmap (1) | `report.vertices == 20u && report.triangles == 24u && !report.tooLarge && report.why.emp...` |
| S33 | Bake: the report holds no triangle count | caught | test_heightmap (1) | `report.vertices == 20u && report.triangles == 24u && !report.tooLarge && report.why.emp...` |
| S34 | Bake: a vertex's z neighbour below is itself (half the slope) | caught | test_heightmap (2) | `upNormals` |
| S35 | ChangeKey: the path is not mixed in | caught | test_heightmap (1) | `HeightmapTerrainSystem::ChangeKey(registry, other, cap) != base` |
| S36 | ChangeKey: a raw file's / the procedural Width is not mixed in | caught | test_heightmap (1) | `HeightmapTerrainSystem::ChangeKey(registry, hills, cap) != hillsKey` |
| S37 | ChangeKey: a raw file's / the procedural Depth is not mixed in | first NOT caught, caught after the test added | test_heightmap (1) | `HeightmapTerrainSystem::ChangeKey(registry, hills, cap) != hillsKey` |
| S38 | ChangeKey: whether the file decoded is not mixed in | equivalent (see below) | none |  |
| S39 | ChangeKey: zero is not remapped (EQUIVALENT: one in 2^64) | equivalent (see below) | none |  |
| S40 | NonUniformScaleWarning: a zero or non-finite scale is described | caught | test_heightmap (1) | `HeightmapTerrainSystem::NonUniformScaleWarning(glm::vec3(nan, 1.0f, 1.0f)).empty()` |
| S41 | Sync: the state is never made (first sight of a terrain would dereference null: caught by a crash) | caught | test_heightmap (exit -11) | `exit -11` |
| S42 | Sync: switched-off entities are never looked for | caught | test_heightmap (3) | `meshes.calls.size() == size_t{2} && registry.get<RenderableComponent>(a).meshID != kNoM...` |
| S43 | Sync: a terrain that left keeps its mesh id | caught | test_heightmap (2) | `registry.get<RenderableComponent>(a).meshID == kNoMeshId && registry.get<RenderableComp...` |
| S44 | Sync: a terrain that left keeps its resource signature (the resolve loop does not look again) | caught | test_heightmap (2) | `registry.get<RenderableComponent>(a).meshID == kNoMeshId && registry.get<RenderableComp...` |
| S45 | Sync: an entity that stopped being a terrain is never forgotten | caught | test_heightmap (3) | `syncEntries(registry) == size_t{1} && syncHolds(registry, off)` |
| S46 | Sync: a terrain with no collider keeps whatever mesh id it had | caught | test_heightmap (2) | `meshes.calls.empty() && registry.get<RenderableComponent>(entity).meshID == kNoMeshId` |
| S47 | Sync: the missing collider is said on every frame | caught | test_heightmap (2) | `loggedCount(Log::Level::Error, "HeightmapTerrain", "no HeightfieldCollider") == 1` |
| S48 | Sync: a changed terrain's mesh is not replaced | caught | test_heightmap (5) | `meshes.calls.size() == size_t{200}` |
| S49 | Sync: a refused terrain keeps the bounds of the last good one | caught | test_heightmap (2) | `registry.get<RenderableComponent>(entity).localBoundsMin == blank.localBoundsMin && reg...` |
| S50 | Sync: the key is never remembered (the terrain is baked again every frame) | caught | test_heightmap (10) | `meshes.calls.size() == size_t{1}` |
| S51 | Sync: the renderable is not handed the new mesh | caught | test_heightmap (11) | `registry.get<RenderableComponent>(entity).meshID == 7u` |
| S52 | CheckNumbers: a NaN scale or thickness reaches the key | caught | test_heightmap (9) | `cache.Get(bad) == nullptr && cache.ImageDecodes() == decodes` |
| S53 | buildInto: a picture that failed to decode is converted | caught | test_heightmap (6) | `loggedCount(Log::Level::Error, "HeightfieldCache", "nothing.png") == 1` |
| S54 | buildInto: a grid Build refused is not reset (an invalid field would be kept as a cached success if Build had half-filled it) | equivalent (see below) | none |  |
| S55 | Trim: the generation never advances (a picture is never let go) | caught | test_heightmap (9) | `cache.ImageCount() == 2` |
| S56 | AdoptSource: a raw square's size is not set | caught | test_heightmap (1) | `collider.width == 129u && collider.depth == 129u` |
| S57 | AdoptSource: the inference is not reported | caught | test_heightmap (1) | `raw.accepted && raw.inferred && collider.sourcePath == "assets/heightmaps/ridge.r16"` |
| S58 | Summarize: the content hash is not read | caught | test_heightmap (3) | `png.contentHash == kRamp16Hash` |
| S59 | Summarize: a decoded file's size is not read | caught | test_heightmap (3) | `png.state == HeightmapTerrainSystem::SourceSummary::State::Decoded && png.width == 8u &...` |
| S60 | pngScanlineBytes: a pass with no pixels counts a row of nothing | caught | test_heightmap (3) | `Heightmap::DecodePng(exact.data(), exact.size(), image, error) && image.width == c.widt...` |
| S61 | pngScanlineBytes: a picture that is not interlaced is counted as seven passes | caught | test_heightmap (120) | `Heightmap::Load(kRamp16Png, 0, 0, ramp, error)` |
| S62 | pngScanlineBytes: the passes are not added up | caught | test_heightmap (12) | `!Heightmap::DecodePng(oneShort.data(), oneShort.size(), image, error) && !image.valid()...` |
| S63 | pngScanlineBytes: the components of a pixel are not counted | caught | test_heightmap (4) | `!Heightmap::DecodePng(oneShort.data(), oneShort.size(), image, error) && !image.valid()...` |
| S64 | Get: the numbers are not checked before the key is made | caught | test_heightmap (6) | `cache.Get(bad) == nullptr && cache.ImageDecodes() == decodes` |
| S65 | Read: the numbers are not checked before the key is made | caught | test_heightmap (1) | `cache.Read(notANumber) == nullptr && cache.FieldBuilds() == 3` |
| S66 | Trim: the generation never advances (a grid is never old) | caught | test_heightmap (9) | `cache.ImageCount() == 2` |
| S67 | buildInto: a grid made from a file is not counted | caught | test_heightmap (6) | `cache.FieldCount() == 0 && cache.FieldBytes() == 0 && cache.FieldBuilds() == 1` |
| S68 | buildInto: a procedural grid is not counted | caught | test_heightmap (2) | `many.FieldCount() == 40 && many.FieldBuilds() == 40` |

Three were **not caught at first** and each got a test: S11 (a decoder that fails left a good picture in the output it was handed: `testAFailedDecodeEmptiesThePictureItWasHandedWhateverItHeld`), S31 (the tangents
were not computed and nothing read them: `testTheBakedTangentsFollowTheTextureCoordinates`) and S37 (the procedural field's depth was not part of the change key, so a
terrain made deeper would have kept its old mesh: a depth-only edit in `testTheChangeKeyIsWhatTheMeshDependsOn`). Three more patterns did not compile at first (S02, S07, S30: an unused variable under `-Werror`) and were rewritten, and so was S61 in the review pass (the deletion left `interlaced` unused: the row now keeps it with a `(void)`).

Five survive, and each is equivalent:

- **S17 and S18** (`InferSquareSide`'s correction down and up): the function takes the square root of a count in a double, rounds it, and checks `n * n == length`; the two
  loops after it nudge the root by one in case the double's square root of a perfect square came out a hair under or over. For a double the square root of an integer below 2^53 is
  correctly rounded and exact for a perfect square, so the loops never run, and `kMaxHeightfieldCells` (2^26) keeps every input far below that. They are the belt for a platform whose
  `sqrt` is not correctly rounded, which the engine's own target list does not have.
- **S38** (whether the file decoded is not mixed into `ChangeKey`) is **M57**'s argument again: the byte is a function of the content hash that follows it.
- **S39** (zero not remapped in `ChangeKey`) is **M07**'s: a key that reaches exactly zero is one in 2^64, and zero is what "never baked" means.
- **S54** (a grid `Build` refused is not reset in `HeightfieldCache::buildInto`, which `Get` and `Read` share): `Heightfield::Build` clears the field on entry and returns false on refusal, so the field is already
  empty and the second reset is a line that says so. `test_heightfield` holds `Build`'s contract (`Build refuses NaN, +inf and -inf and stays empty`): a `Build` that stopped clearing would fail there first.

## The review pass (22 December 2026): M67 to M90 and S60 to S68

The review fixed the heightfield cache's reads and budget (`Read`, the recency `Trim`, `Summarize` through the digest, the NaN sentence), the raw file's length refusal before
the read and the PNG pixel data bound (`walkPng`, `pngScanlineBytes`, the bounded inflate, the CgBI rule), and a mutation pass over exactly those statements was owed. Eight
patterns of the first pass no longer matched what the code had become and were rewritten to the new text (M51 and M56 in the cache, S16 in `rawLengthSentence`, S52 to S54 in
`CheckNumbers` and `buildInto`, S58 and S59 in `Summarize`: the table above holds their results at this commit). The twenty-four new mutants:

- the cache's budget and recency: M67 (every grid goes once over the bound, the drop-all the review replaced), M68 (the grids the last step asked for go too: an off-by-one
  generation), M69 and M70 (a hit and a fresh grid not stamped);
- the readers that keep nothing: M71 (`Read` keeps what it makes), M72 (`Summarize` builds a grid), M73 (`Sync` asks with `Get`), which `testEditModeReadersNeverGrowTheGridCache`
  holds (a drag, a `Sync` and a `Summarize` for every frame, and the cache's grids counted);
- the NaN sentence: M74 (said on every step), M75 (never forgotten), M76 (a procedural terrain says it);
- the raw file: M77 (the length is not checked before the read), M78 (the claimed size is not held to the caps before the read);
- the PNG: M79 (no slack), M80 (a slack of four pictures), M81 to M83 (the scanline arithmetic: an Adam7 pass rounded down, no filter byte, a low-bit row not rounded up to
  a byte), M84 (a stream too short refused from the sizes), **M85 (the one the suite did not hold: see above)**, M86 (only the first IDAT is the stream), M87 (IEND does not end
  the walk), M88 (CgBI not recognised by its first chunk), M89 (the bytes read not counted: the proof that a refused file was not read);
- `DigestOf`: M90 (the picture's size not reported).

The nine new deletions are S60 to S63 (`pngScanlineBytes`: a pass with no pixels, a picture that is not interlaced taken for seven passes, the passes not added up, the
components of a pixel not counted) and S64 to S68 (the numbers not checked in `Get` and in `Read`, `Trim`'s generation never advancing, the two `++m_fieldBuilds`). Every mutant
and every deletion was caught except the same ten that were argued equivalent before; **one** (M85) was not caught at first and got its check. The logs of the run are outside
git (`/home/user/w5-evidence/S25/review-mutants.log`, `review-sweep.log`).

## What this pass could not say

- It ran on GCC 13.3 only: a mutant is caught by what these suites check on this compiler, and a check that is vacuous on MSVC would not be found here.
- It does not mutate the editor's ImGui layer at all: no mutant touches `InspectorPanel.cpp`, `SceneHierarchyPanel.cpp` or `ContentBrowserPanel.cpp`. The decisions those
  panels call are pure functions in `HeightmapTerrainSystem` (`AdoptSource`, `Summarize`, `NonUniformScaleWarning`) and `Heightmap::InferSquareSide`, and those ARE mutated
  (M34, S17, S18, S56 to S59); how a panel draws and what a click does is checked by the headless frame in `test_heightmap` (each state of the Source row draws what it
  needs, and a frame nobody touched changes no number) and by eyes in the handoff (V7).
- It does not mutate `RenderSystem::SyncResources`'s hook; `test_device`'s case holds that one (V6 reruns it on a real driver), and it was found vacuous once by that
  case before any mutant was written (the first `Sync` returned early when no entity was left to own, which stranded a terrain that had been removed; M43 is the
  reverse of that defect and is equivalent).
