# HU5: Non-Latin and right-to-left text: Arabic joining, bidi, CJK breaking, overflow, mirroring

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HU5:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 3-5.5 person-weeks (guess, the row's) | depends on: E0, S13, S14, HU4 (all built) | UPGRADING entry: Behaviour (non-Latin labels) and Data (new optional keys)

S13 gave the UI its fonts (named faces, per-script fallback chains, a glyph atlas that bakes on demand) and HU4 its strings. What is left is what happens to the characters between the two: Arabic letters are not joined, right-to-left text reads backwards, Japanese never wraps (ImGui breaks only at blanks and after some punctuation), a label that is too long runs out of its box, and a right-to-left HUD is a hand-built second scene. S13's stages 5 (`UIText::Layout`) and 6 (`TextShaping`) were designed and not built; this card builds them, plus the row's mirroring. No HarfBuzz and no FriBidi: the engine's own pure functions over tables generated from Python's `unicodedata` 15.1.0, with the installed `libfribidi` used only as a test oracle, loaded with `dlopen` when it is there.

**Built today (checked against the code at `1bdaf1e`)**
- Every UI label is drawn and measured by ImGui. `UISystem.cpp:81` `textExtent` is `ImFont::CalcTextSizeA` and the one measuring call (the stack layout `:357`, `MeasureText` `:645`, the text draw `:1150`); the draws are `ImDrawList::AddText` of the UTF-8 as it is stored.
- ImGui 1.93 WIP wraps at blanks and after `.,;!?"` (`third_party/imgui/imgui_draw.cpp:5540-5700`, `ImFontCalcWordWrapPositionEx`), so a run of kana and ideographs without a space is cut where it happens to pass the width, a `。` can start a line and a `「` can end one.
- `ImWchar` is 16 bit: a code point above U+FFFF has no glyph. `ImFont::IsGlyphInFont` (`imgui_draw.cpp:5407`) asks a face for a glyph without baking it; `ImFontBaked::GetCharAdvance` is what `CalcTextSizeA` sums, scaled by `size / baked->Size`.
- Faces: `UIFonts::Resolve` (`UIFonts.hpp:76`), a face that is not defined draws with the default font (`UISystem.cpp:93` `faceOr`). The fixtures `tests/fixtures/ui/fonts/SupersonicFixtureArabic.ttf` (Latin, Arabic, presentation forms B, U+2026) and `SupersonicFixtureJapanese.ttf` (Latin, kana, a few ideographs, no U+2026); neither holds Hebrew.
- What is drawn: `UISystem::Render` (`UISystem.cpp:700` on) draws shapes, images, panels, buttons, toggles, sliders, text fields, texts and the focus ring, per layer and z. Where an element goes is decided by `UICanvas::Place` through two copies of one helper, `placedRect` (`UISystem.cpp:103`) and `rectFor` (`UIInput.cpp:27`), or by the stack layout's `StackedLayout::rects` (`UICanvas.hpp:138`), or `UICanvas::PlaceMeasured` for a text outside a stack.
- Sliders: `UICanvas::SliderGeometry` and `UpdateSlider` put a horizontal slider's minimum at the left; `UIInput.cpp:364-371` steps it from the keyboard or pad by `result.stepDirection`.
- Registry-context settings that are not scene data: `UIScaleSettings`, `UIHudSettings` (`UICanvas.hpp:61`, `:94`), put back on Stop by `PlayMode.cpp:69-73`, `:121-125`.
- `UITextComponent` (`Components.hpp:2917`) has `wrapWidth`, `font`, `textKey`, `args` and a world-space `align`; no overflow, no line limit, no paragraph alignment, no direction. `UIButtonComponent` (`:3193`) has no overflow. Codec: `ComponentCodec.cpp:816` (write) and `:1889`, `:1918` (read).
- Text fields edit in logical order with a caret computed from it; their contents are drawn as stored.

**Design**

1. **Tables**: `tools/gen_text_tables.py` writes `src/core/TextTables.inc` from `unicodedata` (version 15.1.0 required): bidi classes (with the DerivedBidiClass defaults for unassigned code points), the mirrored-character pairs, the paired brackets, the Arabic presentation forms (from the `<isolated>`, `<initial>`, `<medial>`, `<final>` decompositions, lam-alef ligatures included), Arabic joining types and the CJK break-anywhere ranges. What `unicodedata` does not carry is written out in the generator and said so there: the joining types of the letters that have no presentation forms (by their names' base letter), the mirror pairs whose names do not say which is the other. `tools/check.sh docs` runs `--check` (NOT CHECKED with a Python of another Unicode version).
2. **`core/TextShaping.hpp`** (pure, `std::u32string`, no ImGui, no EnTT): UTF-8 both ways (a malformed sequence is U+FFFD), `ShapeArabic` (joining forms; a form the face lacks leaves the base letter; lam-alef ligates, across harakat, and the marks follow the ligature), bidi levels (P2/P3, W1-W7, N0-N2 with paired brackets, I1-I2) and the line reorder (L1-L4, mirroring). "Simplified" means: explicit embeddings, overrides and isolates are ignored (their characters are removed like a BN), so one paragraph is one level run. Option `hyphenJoinsNumbers` (off): a hyphen between two numbers of the same kind stays with them, so `1-2` stays `1-2` after Arabic letters. Format characters (ZWJ, ZWNJ, LRM and the rest) are dropped from the visual string after they have done their work.
3. **`core/UIText.hpp`** (pure layout over a measuring callback): `Layout(utf8, style, metrics)` gives visual lines, each with its width and x offset, the block's size and the font size used. Style: wrap width, max width, max lines, `Overflow {Visible, Clip, Ellipsis, ShrinkToFit}`, smallest shrink scale (0.5), `Align {Start, Left, Center, Right, End}`, `Direction {Auto, LeftToRight, RightToLeft, AsIs}`, the canvas direction and the hyphen option. Greedy wrap at blanks, after a hyphen before a letter, at U+200B and between CJK characters except before a character that may not start a line or after one that may not end it (kinsoku); a word wider than the line is broken by code point, combining marks staying with their base. Ellipsis is U+2026 when the face has it, else `...`. ShrinkToFit tries whole pixel sizes down to the smallest, then ellipsises there. Shape the whole paragraph, level it, break the logical text, reorder each line.
4. **The legacy path is the default**: `UIText::NeedsLayout(utf8, style)` is false for a label with no right-to-left or Arabic character, no CJK to wrap, visible overflow, no line limit and start alignment in a left-to-right canvas, and such a label is measured and drawn by the same ImGui calls as before. A test holds that the vertices are the ones the old calls make.
5. **Components**: `UITextComponent` gains `overflow`, `maxLines`, `maxWidth`, `minFontScale`, `paragraphAlign`, `direction`; `UIButtonComponent` gains `overflow` (the caption fitted into the button's width less 10 units a side). Codec keys written only when not the default; inspector fields. Toggle captions, button captions and field placeholders are shaped and reordered when they need to be; a field's typed contents are not (the caret is computed in logical order).
6. **Direction**: `UICanvas::UIDirectionSettings { direction: LeftToRight | RightToLeft | FollowLanguage, hyphenJoinsNumbers }` in the registry context (absent is left to right; not scene data, not saved, not hashed; put back on Stop as the scale is). `FollowLanguage` reads HU4's language (`ar`, `fa`, `he`, `ur` and the other right-to-left languages, or an Arabic or Hebrew script subtag).
7. **Mirroring** (right to left only): every screen-space rectangle and point is reflected about the game rectangle's vertical middle, so anchors, offsets and stack order mirror together, for drawing and for hit testing from the one layout. A panel fills from its right, a toggle's box is on the right with its caption to the left, a horizontal slider has its minimum at the right and left/right steps swap. World-space elements are not mirrored (they are on the world's points); pictures and skins are not flipped. Default paragraph alignment in a mirrored canvas is right.
8. **A game's opt-in**: the manifest key `UIDirection` (`ltr`, `rtl`, `language`; written only when set) and `--ui-direction`, which wins.

**Steps**
1. This card (commit alone).
2. The legacy-path pin: a new suite `tests/test_textlayout.cpp` draws today's labels through `UISystem::Render` and compares them vertex for vertex with the ImGui calls written out in the test, before anything in `UISystem.cpp` changes.
3. The generator, the tables, UTF-8 and `ShapeArabic`: new suite `tests/test_textshaping.cpp`, with the FriBidi comparison of the tables and of the shaping.
4. Bidi: levels, reorder, mirroring, the hyphen option, with the FriBidi comparison of whole strings.
5. `UIText::Layout`: wrap, kinsoku, line limit, ellipsis, shrink, alignment, over a fake fixed-advance metric.
6. Components, codec, inspector and the canvas: draw and measure through `Layout` when needed (UPGRADING in the same commit).
7. Direction settings, mirroring in draw and input, the manifest key and flag (UPGRADING in the same commit).
8. Docs, queue rows, tracker, `## As built`.

**Tests and controls**
- Joining: isolated, initial, medial, final for a dual-joining letter; a right-joining one ends a join; ZWJ and ZWNJ; a haraka is transparent; lam-alef, also with a mark between; a face without the forms keeps base letters. **Control**: a face that has them gives another string.
- Tables against FriBidi over every code point (bidi class, mirror, bracket) and over the Arabic blocks (joining types). Random seeded strings: levels and visual string equal. **Control**: the same comparison with one input character changed must report a difference. NOT CHECKED, printed, without the library (the suite ends Skipped).
- Bidi by hand: a Latin word in Arabic, numbers after Arabic letters, brackets mirrored, a trailing space at the paragraph level, `1-2` with the option on and off (on and off differ).
- Layout: the wrap points of Latin and Japanese with `。` and `「`, max lines, ellipsis width inside the limit, shrink stops at the smallest scale then ellipsises, alignment offsets. **Control**: the same text with a wider limit is one line.
- Canvas: the legacy pin of step 2; an Arabic label draws joined glyphs in visual order (and differs from the legacy draw); a mirrored canvas puts a top-left label at the top right, a horizontal stack in reverse order, a click where the picture is, and a slider dragged to the left end at its maximum. **Control**: with the setting left to right the same clicks miss.
- Codec: round trip, and a scene without the keys is written byte for byte as before. `--ui-direction` and `UIDirection` parsed and refused; Stop puts the setting back.

**Owner decisions** (the simplest choice that does not close the other door; all recorded in the [local testing queue](../../2026-12-05-local-testing-queue.md), section 5)
- Lam-alef ligates even with harakat between (Unicode says it is mandatory; FriBidi does not).
- The hyphen rule of Magic Portals is an option, off.
- Persian and Urdu letters come with the presentation forms; Hebrew needs bidi only; no font is added for either.
- Explicit embeddings and isolates are ignored.
- Mirroring is per canvas, not per element; pictures are not flipped; typed field text is left as it is.
- A right-to-left canvas changes where clicks land, and nothing a recording holds: a click is recorded by its widget and slider and toggle values are recorded, so a recording made one way replays the other way round. Only a game's own hit test inside a tick differs.

**Not built**: world-space `BitmapFont` text, bidi or caret movement in text fields, IME, harakat positioning, Indic, Thai, Hebrew niqqud placement, explicit bidi embeddings and isolates, per-element mirroring, mirrored pictures, script ABI calls for direction or overflow, code points above U+FFFF.

## As built

Built on `cloud/bk-ui` after HU4, 25 December 2026, GCC 13.3, Linux x64, Release with `-DSUPERSONIC_WERROR=ON`. No script ABI change (14.17 stays).

### Commits

| Commit | What it is |
|---|---|
| `e39c81a` | this card |
| `63f35a0` | the new suite `test_textlayout`: a plain label's picture held against the calls written out, before anything changed |
| `046d1e0` | `tools/gen_text_tables.py`, `core/TextTables.inc`, `core/TextShaping.hpp` (UTF-8, Arabic joining), the new suite `test_textshaping`, the golden check in `tools/check.sh docs` |
| `fce0829` | the simplified bidirectional order, compared with FriBidi |
| `e170588` | `core/UIText.hpp`: wrap, kinsoku, line limit, ellipsis, shrink, alignment |
| `a2e4c9f` | the components, the codec, the inspector and the canvas (UPGRADING) |
| `e8dfb23` | `UIDirectionSettings`, the mirrored canvas, `UIDirection` and `--ui-direction` (UPGRADING) |
| the closing commit | this section, the documentation, the queue rows, the owner decisions, the tracker row |

### Where it differs from the design above

- **Navigation is not reflected element by element.** The candidates are reflected back into the left-to-right layout and the frame's left and right are swapped, which covers focus movement, the first focus, wrapping and a slider's steps with one rule.
- **`direction` is on the button, the toggle and the field too** (a review found the captions and placeholders shaped with no way to say otherwise): `"Direction"` on `UIButton`, `UIToggle` and `UITextField` (the placeholder), written only when set, with a combo in the inspector.
- **The packager carries the project manifest's `UIDirection`**, as it carries the joint palette's size; an export preset has no key of its own for it.
- **The FriBidi comparison leaves out** code points that are unassigned or newer than the library's tables, a combining mark on a directing character, and a mark on a neutral directly before a bracket (FriBidi loses the pair there; the engine's answer is held by hand cases).
- **A text field's placeholder** is shaped but, like the typed text, stays at the left of its box in a mirrored canvas (unless the field has `bidiEditing`, added later: below).

### Seen to fail first, and controls

The cases were run against stubs (declarations only) and failed before the code: `test_textshaping` 43 checks (the order cases later 22), the layout cases of `test_textlayout` 57, the canvas and codec cases 17, the direction cases 34 with `test_launchoptions` 4, `test_gameruntime` 9 and `test_packaging` 1. The legacy pin is the other way round: it passes on the unchanged `UISystem.cpp`, before and after. Controls inside the suites: a one-pixel shift and a changed digit are seen by the pin; each FriBidi comparison sees a wrong answer put in its place (a table of nothing but L, a table that joins nothing, a shaping that does not ligate, a line drawn backwards); an Arabic label differs from the call that draws the stored string; a wider limit is one line; left to right the mirrored clicks miss. Mutants of the finished code: five in the layout (one survived, cutting a combining mark alone, and got its case), and the row reflection, the navigation swap and the slider's reflected pointer removed together (8 failures).

### Owner decisions

As listed above, and: a label's direction defaults to `Auto` (a string shaped by hand sets `AsIs`); `Left` and `Right` alignment are physical and only `Start` and `End` follow the direction. All are in the backlog table of section 5 of the [local testing queue](../../2026-12-05-local-testing-queue.md).

### Left

The rows BK.HU5.01 to 05 of the local testing queue. Not built: what the design's "Not built" lists, except the two added later below. The row asks for the two games' shaping tests to be carried across and run against the engine: their sources are not available here, so the engine's cases are its own and FriBidi is the outside oracle; the hyphen option is built from the row's one-line description of the Magic Portals rule.

### Added later (27 December 2026)

A text field under a right-to-left HUD, and the caret and selection in bidirectional text, opt-in per field (`UITextFieldComponent::bidiEditing`, `"BidiEditing"`, off so
that no existing field's picture or input changes). `core/UIFieldText.hpp` lays the typed line out as cells in the order drawn, each with the bytes it stands for, and
moves, clicks, selects and scrolls on them; `UIInput` edits through it and `UISystem` draws it. Design choices: a letter with its marks (and any directing characters after
it) is one step; a lam-alef ligature is two half cells (a mark on the alef, drawn after the ligature, adds its width to the lam's half: the review of 27 December found that
it had given the alef a second cell, which trapped the arrows); Home and End are the logical start and end; an arrow without Shift collapses a selection to the end of it on that
side of the screen. Seen to fail first against stubs (`test_textlayout`, 55 failures) and, for the input side, with the screen path switched off (`test_uiinput`, 14).
Still not built: clipboard, word jumps, IME, a second line.

