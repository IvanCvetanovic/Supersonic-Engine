# Third-Party Licenses

Supersonic Engine vendors every dependency under `third_party/` rather than
fetching them at build time. That means a copy of this repository redistributes
them, and their copyright notices have to travel with it — which is what this
file is for.

All of them are permissive. None is copyleft, and none imposes a condition on
what you may build with the engine beyond keeping the notices below.

| Component | Version | License | Copyright |
|---|---|---|---|
| [EnTT](https://github.com/skypjack/entt) | 3.13.2 | MIT | © 2017–2023 Michele Caini |
| [GLFW](https://www.glfw.org/) | 3.4 | zlib/libpng | © 2002–2006 Marcus Geelnard, © 2006–2019 Camilla Löwy |
| [GLM](https://github.com/g-truc/glm) | 1.0.1 | The Happy Bunny License **or** MIT, at your option | © 2005 G-Truc Creation |
| [Dear ImGui](https://github.com/ocornut/imgui) | 1.93.0 WIP, docking branch | MIT | © 2014–2026 Omar Cornut |
| [ImGuizmo](https://github.com/CedricGuillemet/ImGuizmo) | 1.92.5 WIP | MIT | © 2016–2026 Cedric Guillemet and contributors |
| [stb](https://github.com/nothings/stb) (`stb_image`, `stb_image_write`, `stb_vorbis` 1.22) | `stb_image` 2.30, `stb_image_write` 1.16 | Public domain (Unlicense) **or** MIT, at your option | Sean Barrett |
| [dr_mp3](https://github.com/mackron/dr_libs) (`dr_libs`) | 0.7.4 | Public domain (Unlicense) **or** MIT No Attribution (MIT-0), at your option; its minimp3 core is CC0 | David Reid; minimp3 by Lion (lieff) |
| [dr_flac](https://github.com/mackron/dr_libs) (`dr_libs`) | 0.13.4 | Public domain (Unlicense) **or** MIT No Attribution (MIT-0), at your option | David Reid |
| [tinygltf](https://github.com/syoyo/tinygltf) | v2.8.10 | MIT | © 2015–present Syoyo Fujita, Aurélien Chatelain and contributors |
| [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator) | 3.1.0 | MIT | © 2017–2024 Advanced Micro Devices, Inc. |
| [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) | 1.3.290 | Apache-2.0 **or** MIT, at your option | © 2015–2023 The Khronos Group Inc. |
| [Inter](https://github.com/rsms/inter) | 4.0 | SIL Open Font License 1.1 | © 2016 The Inter Project Authors |
| [Font Awesome Free](https://fontawesome.com) (Solid) | 6.x | SIL Open Font License 1.1 (fonts) | © Fonticons, Inc. |
| [Khronos PBR Neutral tone mapper](https://github.com/KhronosGroup/ToneMapping) | `main`, fetched 26 December 2026 | Apache-2.0 | © The Khronos Group Inc. |
| [three.js](https://github.com/mrdoob/three.js) (its AgX tone mapping, after Filament's and Blender's) | `dev`, fetched 26 December 2026 | MIT | © 2010–2026 three.js authors |
| [bgfx](https://github.com/bkaradzic/bgfx) (its ACES filmic fit, K. Narkowicz's) | `master`, fetched 26 December 2026 | BSD-2-Clause | © 2010–2026 Branimir Karadzic |
| [Android NDK](https://developer.android.com/ndk) (`native_app_glue`, Android builds only) | the NDK the game is built with | Apache-2.0 | © The Android Open Source Project |
| [MoltenVK](https://github.com/KhronosGroup/MoltenVK) (Apple builds, only when `SUPERSONIC_MOLTENVK_LIBRARY` names it) | the one linked | Apache-2.0 | © The Brenwill Workshop Ltd. |

## Full texts

A folder that ships a built program carries no `third_party/`, so the texts travel as files of their own: in a packaged game they are the files
beside this one, and in this repository they are in `licences/`. `licences/index.tsv` names the lines each was taken from, and
`tools/verify-notices.sh` (part of `tools/check.sh docs`) holds them to it. The Android NDK and MoltenVK have no source in this tree: their
files are the Apache-2.0 text, and their copyright holders are the ones the table names.

Each dependency in the tree ships its own licence text there:

```
third_party/entt-3.13.2/LICENSE
third_party/glfw-3.4/LICENSE.md
third_party/glm/copying.txt
third_party/imgui/LICENSE.txt
third_party/VulkanMemoryAllocator-3.1.0/LICENSE.txt
third_party/Vulkan-Headers-1.3.290/LICENSE.md
third_party/Vulkan-Headers-1.3.290/LICENSES/          Apache-2.0.txt, MIT.txt
third_party/tonemapping/Khronos-LICENSE.md
third_party/tonemapping/three-LICENSE
third_party/tonemapping/bgfx-LICENSE
```

Seven carry their licence in a comment in the file rather than in a separate file:

```
third_party/dr_libs/dr_flac.h          dual public-domain (Unlicense) / MIT-0, at the foot of the file
third_party/dr_libs/dr_mp3.h           dual public-domain (Unlicense) / MIT-0, then minimp3's CC0 note, at the foot of the file
third_party/imguizmo/ImGuizmo.h        MIT, at the top of the file
third_party/stb/stb_image.h            dual public-domain / MIT, at the foot of the file
third_party/stb/stb_image_write.h      dual public-domain / MIT, at the foot of the file
third_party/stb/stb_vorbis.c           dual public-domain / MIT, at the foot of the file
third_party/tinygltf/tiny_gltf.h       MIT, at the top of the file
```

## The tone-map operators

`third_party/tonemapping` holds no code that is compiled. It holds the three sources the finishing composite's operators are copied from, each
with its licence: `assets/shaders/bloom_composite_fx.frag` and its CPU twin `src/renderer/CompositeMath.hpp` carry their constants, and
`tests/test_screenoverlay.cpp` holds the two to these files' numbers. A built game holds the shader's SPIR-V, so it carries their notices.

## dr_mp3

`third_party/dr_libs/dr_mp3.h` is the decoder behind `AudioClip::LoadMp3` on
every platform but Windows (Windows plays an MP3 through Media Foundation), and
behind the length the audio ledger measures an MP3 as on every platform, Windows
included (`AudioClip::LoadForLength`). It
is kept byte for byte as it was taken, and `.gitattributes` marks it `-text` so
no checkout rewrites its line endings.

| | |
|---|---|
| Version | `DRMP3_VERSION_STRING` `0.7.4`; the header's own banner reads "v0.7.4 - TBD", i.e. a development revision after v0.7.3 (Penumbra's note on its copy says it carries the fixes for an overflow and a heap-buffer over-read in the Xing/Info tag parser; that is its statement, not checked here) |
| Upstream | https://github.com/mackron/dr_libs (`dr_mp3.h`), by David Reid, based on [minimp3](https://github.com/lieff/minimp3) by Lion (lieff) |
| Taken from | Penumbra's copy at `game/third_party/dr_mp3/dr_mp3.h`, which is the file its game ships. Penumbra's `dr_mp3.c` records the upstream revision as commit `51e61d308dde6b437fce0c5fabb32cd86b40f4d7`, 2026-08-31; that revision is Penumbra's statement and was not checked against upstream when this was added. The checksum below is of the file |
| Size, sha256 | 209,166 bytes, `997b7ee18de6e6b81e2a83f1ea9fc62aef25c62b28d48db95635f49e65de0a2f` |
| Licence | The choice of the two alternatives below, both stated at the end of the file. Neither asks for attribution; the notices are kept here and in the file |
| Compiled | once, in `src/core/DrMp3Implementation.cpp`, with `DR_MP3_NO_STDIO` (the engine opens its files itself) and with its warnings silenced like the other vendored implementations; the engine's own decoder, `src/core/Mp3Decode.cpp`, includes only its declarations |
| A game with its own copy | The include path to this header is private to `SupersonicCore`, but the library's plain C `drmp3_*` symbols are in `SupersonicCore.lib`/`.a`. A game that links its own dr_mp3 as a static library (either order), or as an object file before the engine's archive, links; as an object file after the engine's archive it gets "multiple definition of `drmp3_*`" (GNU ld, measured against Penumbra's `dr_mp3.c`; MSVC's linker was not tried). When it moves to this engine it can drop its copy |

The licence text, as it stands at the end of the file (the minimp3 notice follows):

```
This software is available as a choice of the following licenses. Choose
whichever you prefer.

===============================================================================
ALTERNATIVE 1 - Public Domain (www.unlicense.org)
===============================================================================
This is free and unencumbered software released into the public domain.

Anyone is free to copy, modify, publish, use, compile, sell, or distribute this
software, either in source code form or as a compiled binary, for any purpose,
commercial or non-commercial, and by any means.

In jurisdictions that recognize copyright laws, the author or authors of this
software dedicate any and all copyright interest in the software to the public
domain. We make this dedication for the benefit of the public at large and to
the detriment of our heirs and successors. We intend this dedication to be an
overt act of relinquishment in perpetuity of all present and future rights to
this software under copyright law.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

For more information, please refer to <http://unlicense.org/>

===============================================================================
ALTERNATIVE 2 - MIT No Attribution
===============================================================================
Copyright 2023 David Reid

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

    https://github.com/lieff/minimp3
    To the extent possible under law, the author(s) have dedicated all copyright and related and neighboring rights to this software to the public domain worldwide.
    This software is distributed without any warranty.
    See <http://creativecommons.org/publicdomain/zero/1.0/>.
```

## dr_flac

`third_party/dr_libs/dr_flac.h` is the decoder behind `AudioClip::LoadFlac` (S11) on every platform. It is kept as it
was taken but for one marked local change (below), and `.gitattributes` marks it `-text` so no checkout rewrites its
line endings.

| | |
|---|---|
| Version | `DRFLAC_VERSION_STRING` `0.13.4`; the header's own banner reads "v0.13.4 - TBD", i.e. a development revision after v0.13.3 |
| Upstream | https://github.com/mackron/dr_libs (`dr_flac.h`), by David Reid |
| Taken from | `https://raw.githubusercontent.com/mackron/dr_libs/51e61d308dde6b437fce0c5fabb32cd86b40f4d7/dr_flac.h`, the commit `51e61d308dde6b437fce0c5fabb32cd86b40f4d7` that Penumbra's `dr_mp3.c` records for its dr_mp3 and from which the dr_mp3 beside this file was shown to be byte for byte the same (sha256 `997b7ee1...`, the file above) when this was added, so the commit and the way it was fetched are both the one already trusted for that file. Fetched through the cloud session's HTTPS proxy into an empty directory and checked by the sha256 below before it was copied here; nothing else came with it |
| Size, sha256 | As taken: 531,577 bytes, `d947f54784467160d30dca540542bf92ced94965703e5deeb9e82db2ec5e0c02`. With the local change: 532,038 bytes, `5229ecf2de058eccf4a756fcb56daf45d58834e1b28835d465d97654ab3a3aab` |
| Licence | The choice of the two alternatives at the end of the file, identical to dr_mp3's: Unlicense (public domain) or MIT No Attribution (MIT-0), "Copyright 2023 David Reid". Neither asks for attribution; the notices stay in the file |
| Compiled | once, in `src/core/DrFlacImplementation.cpp`, with `DR_FLAC_NO_STDIO` (the engine opens its files itself) and `DR_FLAC_NO_OGG` (FLAC inside Ogg is not read, which also leaves out the container code a hostile file could otherwise reach), with its warnings silenced like the other vendored implementations; the engine's own decoder, `src/core/FlacDecode.cpp`, includes only its declarations, with the same two macros |
| A game with its own copy | As for dr_mp3: the include path is private to `SupersonicCore` but the plain C `drflac_*` symbols are in `SupersonicCore.lib`/`.a`, so a game that links its own dr_flac as an object file after the engine's archive gets "multiple definition of `drflac_*`" (reasoned from the dr_mp3 case, which was measured with GNU ld; not tried for dr_flac). Neither live game uses dr_flac |

The licence text is the one at the end of the file, and is the same as dr_mp3's above without the minimp3 note.

## Fonts

The editor embeds two typefaces as compressed byte arrays in
`src/editor/fonts/`, rather than loading them from disk — a packaged build has
to carry its own text, and `GamePackager` produces standalone folders.

Both are subset to what the editor draws (Latin plus thirty-six icon glyphs),
which is why the embedded arrays are a fraction of the original files. Subsetting
does not change the licence.

```
src/editor/fonts/Inter-OFL.txt              Inter, SIL OFL 1.1
src/editor/fonts/FontAwesome-LICENSE.txt    Font Awesome Free
```

Font Awesome Free is multi-licensed: the **font files are SIL OFL 1.1**, the
icons themselves are CC BY 4.0, and its code is MIT. Only the font is used here.

### Test fixtures: the UI font faces (S13)

`tests/fixtures/ui/fonts/` holds four small fonts that only the engine's own suites and the `ui_text.scene` capture load. They are NOT shipped by the editor, the
packager or any game, and the engine ships no UI font of its own: a game that wants a face for its HUD names its own files in a font table
(`core/UIFonts.hpp`). Each is a subset of a font that allows modification and redistribution, **renamed as its licence requires of a modified font**, with the
licence text beside it:

```
tests/fixtures/ui/fonts/SupersonicFixtureArabic.ttf    a subset of DejaVu Sans Bold: Latin, Arabic and the Arabic Presentation Forms-B, U+2026 and U+FFFD
tests/fixtures/ui/fonts/LICENSE-DejaVu-Bitstream-Vera.txt    Bitstream Vera licence (copyright 2003 Bitstream, Inc.; DejaVu's own changes are in the public domain)
tests/fixtures/ui/fonts/SupersonicFixtureJapanese.ttf  a subset of IPAGothic: Latin, hiragana and katakana, the CJK punctuation of a kinsoku table and a few ideographs
tests/fixtures/ui/fonts/LICENSE-IPAFont-1.0.txt        IPA Font License v1.0 (copyright 2007-2011 Information-technology Promotion Agency, Japan)
tests/fixtures/ui/fonts/SupersonicFixtureOpenType.otf  four glyphs of the Arabic fixture's DejaVu outlines (space, A, B, C), redrawn as CFF outlines: the OpenType form ('OTTO')
tests/fixtures/ui/fonts/SupersonicFixtureCollection.ttc  two of those subsets (A and B, C and D) in one TrueType collection ('ttcf')
tests/fixtures/ui/fonts/make_cff_and_collection_fixtures.py  how the last two were made (fontTools), from the Arabic fixture; they carry its licence
```

The Bitstream Vera licence allows these files to be bundled and sold with software; a modified font must not be called "Bitstream" or "Vera", which is why the
subset is named `Supersonic Fixture Arabic`. The IPA Font License v1.0 allows redistribution of a modified font under that licence with the licence text and a
different name, and asks that the modified font not use the name "IPA" or "IPAGothic"; the subset is named `Supersonic Fixture Japanese`. The card that
introduced them (S13) planned two Noto subsets copied from a game's own fonts; those were not available where the fixtures were made, and a swap to them is a
file copy and a line of `fonts.json` (the handoff of S13 says how).

## Code bundled inside those dependencies

`tinygltf` vendors further components of its own, each under its own notice
inside the file:

- `third_party/tinygltf/json.hpp` — [nlohmann/json](https://github.com/nlohmann/json) 3.12.0, MIT, © 2013–2025 Niels Lohmann,
  which itself incorporates Hedley (MIT, © 2016–2021 Evan Nemerson), the Grisu2 float printer (MIT, © 2009 Florian Loitsch)
  and a UTF-8 decoder (MIT, © 2008–2009 Björn Höhrmann). Their notices are `licences/tinygltf-bundled.txt`.
- Base64 decoding by René Nyffenegger, and a portion adapted from
  [dlib](http://dlib.net) (Boost Software License, © 2003 Davis E. King) — both
  noted inline in `tiny_gltf.h`.

## Local changes to vendored code

Marked `SUPERSONIC PATCH` in the source, so an upgrade can find and re-apply or drop them.

- `third_party/tinygltf/tiny_gltf.h`, `ParseImage`: an image's buffer view is bounds-checked
  before `&buffer.data[byteOffset]` is formed. A crafted `byteOffset` (2^64 - 2 in
  `test_gltf`) used to index far outside the vector - undefined behaviour, and a modal CRT
  assertion under MSVC's debug STL that hung a CI job for 86 minutes. A view outside its
  buffer is passed to the image callback as no bytes; a view inside it is unchanged.
- `third_party/stb/stb_vorbis.c`, the comment header's parse (`start_decoder`, after the vendor string): a damaged
  Ogg's count of user comments, or a comment's length, could leave `comment_list_length` above what was allocated
  (the list's byte size wrapped the 32-bit size `setup_malloc` takes, or the allocation failed, or a comment's
  allocation failed with entries behind it never set), and `vorbis_deinit` then freed through a null or garbage
  pointer: a segmentation fault on a damaged file. The count now says only what is allocated and set to NULL, a count
  over 2^20 and a length that is negative or past 0x7ffffff0 are refused as `VORBIS_invalid_setup`. Nothing on the
  path of a valid file changed. Held by `testADamagedOggCommentHeaderIsRefusedAndNeverCrashes` in `tests/test_audio.cpp`.
- `third_party/stb/stb_vorbis.c`, `crc32_init`: the CRC table is filled once, behind a function-local static, instead of
  on every open. An open rewrote it while a streaming voice's thread was reading it: a data race that ThreadSanitizer
  reported in `test_audio`. The values are the same. Held by `tools/check.sh tsan`.
- `third_party/dr_libs/dr_flac.h`, the binary search of a seek (`drflac__seek_to_pcm_frame__binary_search_internal`): while
  the search had only reached the first frame (a truncated file), the estimate of how far ahead to look was 0/0, and the
  NaN was converted to an unsigned integer: undefined behaviour, reported by UBSan in `test_audio`. A number that is not
  one, or is too large, now means the far end of the search range, which is what x86 made of the NaN. An infinite
  estimate (a damaged file in which a later frame claims sample 0) takes the far end too, where a GCC x86-64 build
  turned it into 0 and stayed at the last offset. The NaN is held by `testAStreamThatRunsOutBeforeItsLengthEndsThere`
  in a UBSan build with `float-cast-overflow`; no test holds the infinite case.

Dear ImGui embeds the ProggyClean bitmap font by Tristan Grimmer, covered by
ImGui's own MIT licence.

GLFW's `third_party/glfw-3.4/deps/` holds two things a build can compile. A Wayland build generates C from the nine protocol files
of `third_party/glfw-3.4/deps/wayland/`, each with an MIT-style notice (`licences/GLFW-wayland-protocols.txt`, shipped from every
build). The headers of `third_party/glfw-3.4/deps/mingw/` (from Wine, LGPL 2.1 or later, and from mingw-w64, public domain) are on
the include path only of a MinGW build whose toolchain has no XInput or DirectInput headers of its own.

`third_party/imgui/misc/fonts/` also holds five example typefaces that ImGui
ships beside its sources. Nothing in this engine's build or its packaged output
loads them - the editor's own faces are the two above - but they are in the tree,
so a copy of the repository redistributes them. Their licences, as ImGui's own
`docs/FONTS.md` records them:

| File | Author | License |
|---|---|---|
| `Roboto-Medium.ttf` | Christian Robertson | Apache-2.0 |
| `Cousine-Regular.ttf` | Steve Matteson (digitized data © 2010 Google Corporation) | SIL OFL 1.1 |
| `DroidSans.ttf` | Steve Matteson | Apache-2.0 |
| `ProggyTiny.ttf` | Tristan Grimmer | MIT |
| `Karla-Regular.ttf` | Jonathan Pinhorn | SIL OFL 1.1 |

## Assets

Everything under `assets/` — shaders, branding, procedural textures and the
glTF test fixtures — is the engine's own work and falls under the project
licence in [LICENSE](LICENSE). The one exception worth checking before a public
release is `assets/audio/ambient.wav`, which predates this file; confirm its
provenance if you did not author it yourself.

## Reporting an omission

If something is attributed incorrectly or is missing here, that is a bug worth
filing. Open an issue and it will be corrected.
