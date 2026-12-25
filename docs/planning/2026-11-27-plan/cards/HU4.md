# HU4: Localisation core: system language query, string tables, plurals, UI text keys

Part of the [detailed plan](../../2026-11-27-detailed-plan.md); [all cards](../README.md); [tracker](../../2026-11-27-plan-tracker.md). The row is `#### HU4:` in [hidden-rows.md](../hidden-rows.md). Costs are guesses. Re-open every file the card cites: line numbers move.

Backlog (unplaced) | lane: cloud | 2.5-4.5 person-weeks (guess, the row's) | depends on: S4, S13, S14, S20 (all built) | UPGRADING entry: additive

A string table for the engine's own UI components, plural rules for the eleven languages the two games ship, and the OS language query. Presentation only: nothing here is in the state hash, the replay file or a checkpoint. A game that ships no `assets/lang/` table and sets no key sees no change.

**Built today (checked against the code at `b763724`)**
- `UITextComponent::text`, `UIButtonComponent::label` and `UITextFieldComponent::placeholder` are literal `std::string`s (`src/core/Components.hpp:2916`, `:3187`, `:3255`). Text is measured in `layoutStacksImpl` (`UISystem.cpp:435`) and drawn in `Render` (buttons `:941`, fields `:1077`, labels `:1117`); `ResolvePointerOwner` (`:654`) lays the same way, so a hit area follows what is drawn.
- There is no string table, no plural rule and no OS language query. `PlayerSettings::language` (S20) is an optional tag that is saved and loaded and that nothing applies (`PlayerSettings::Apply`, `PlayerSettings.cpp:646`).
- A UI click is recorded in a replay by the button's stable id (`UIInput::ClicksThisTick`; `test_replay`'s churned-registry case), not by a position to be laid out again, so a label that is longer in another language cannot move a recorded click.
- The UI components are in no `StateHash` domain. A component's authored fields go through `ComponentCodec` (`UIText` written at `ComponentCodec.cpp:791`, read at `:1861`), which the editor's undo and Play/Stop use.
- The script `ui` block is eight slots (`ScriptPluginApi.h`, `SupersonicScriptUI`, the last is `wasSubmitted`); `scriptUiSetText` (`ScriptEngine.cpp:432`) writes a label, a button label or a field's text. The minor is 14.16.
- S13's font table is loaded at startup from `--fonts`, the manifest's `"Fonts"` or `assets/fonts/fonts.json` (`GameRuntime::ResolveFontTable`, `SupersonicApp.cpp:199-222`; a game whose table cannot be read stops, the editor logs). `GamePackager.cpp:451-464` packages what the project names; the default export trees have no `lang` (`ExportPreset.hpp:34`).

**Design**

1. **`core/Locale`.** `Locale::LanguageOf(tag)` is the language subtag: the part before the first of `_ - . @`, lowercased (the games' own parse rule). `Locale::TagOf(posixName)` makes a tag of a POSIX name (`pt_BR.UTF-8` is `pt-BR`; `C`, `POSIX` and empty are nothing). `FromPosixEnvironment(LC_ALL, LC_MESSAGES, LANG, LANGUAGE)` and `FromWindowsList(multiString)` are pure. `SystemLanguages()` asks the OS: `GetUserPreferredUILanguages` on Windows, the environment elsewhere (so Android and iOS answer nothing; their queries are not built). `Pick(supported, saved, system)` answers the saved language when the tables have it, else the first system language they have (the whole tag, then the subtag), else `en`.
2. **`core/PluralRules`.** CLDR cardinal categories (`zero one two few many other`) as pure functions of a decimal number written as text (operands `i` and `v`), for `en de es it pt fr tr ru uk ja ar`. An unknown language uses the English rule (a table with only `other` falls back to it anyway).
3. **`core/StringTable`.** One JSON file per language, `{"language": "de", "strings": {"key": "text", "other key": {"one": "...", "other": "..."}}}`. `Find` follows the chain the tag, its language subtag, `en`, then the key itself; the plural rule is that of the language the string came from. `{name}` and `{1}` are placeholders, `{{` and `}}` are braces, an unknown placeholder is left as written. The plural number is the argument `count`, else the first. A key the current language does not have is logged once per key and language.
4. **`core/Localisation`** is the object in the registry context: the table, the current tag, and pseudo-localisation. `PseudoText` swaps ASCII letters for Latin-1 accented ones (the default font has them), pads by 30 percent (rounded up) and brackets the string; placeholders are left alone.
5. **Components.** `textKey` and `args` (`TextArg {name, value}`) on the three, empty by default. Codec keys `"TextKey"` and `"Args"` (an array of `[name, value]` pairs), written only when set, so an existing scene saves byte for byte. No new component, so no `RuntimeState` row.
6. **UI.** One helper gives the string to show: the literal when the key is empty or there is no `Localisation`, else the table's. Layout, hit areas and drawing all use it. The literal path takes no allocation. The inspector edits the key and the arguments and shows what they resolve to.
7. **Script ABI 14.17.** `ui` gains `setTextKey(entity, key)` and `setTextArg(entity, name, value)` after `wasSubmitted`. `setText` clears the key, so the literal it writes is what is drawn.
8. **Loading.** The manifest's `"Strings"` (a folder, beside the game first), else `assets/lang/` when its `en.json` is an engine table (another format, such as a game's own, is left alone). Loaded at startup; the current language is `--language <tag|pseudo>`, else, on a run that reads live input, `Locale::Pick` over the system's languages, else `en` (so `--hidden`, `--replay` and captures do not depend on the machine). `PlayerSettings::Apply` sets the saved language when a table is loaded and `--language` did not choose. The packager adds `assets/lang/` when it is there and names a non-conventional folder in the manifest.
9. **Checker.** `core/StringCheck` reports, against `en`: keys used by a scene or prefab that no table has, keys a language lacks, keys no scene uses (a warning: a script may use them), placeholder mismatches, and plural forms a language is missing. `SupersonicEngine --check-strings <folder>` runs it over `assets/scenes` and `assets/prefabs` and exits 0, 1 (problems) or 2 (cannot read), with no window.

**Steps**
1. This card (commit alone).
2. `Locale` and the new suite `tests/test_localisation.cpp` (`add_engine_test`, counts, README row).
3. `PluralRules`.
4. `StringTable` and `Localisation` (placeholders, chain, logging, pseudo).
5. Components, codec, undo.
6. UI resolution and the inspector.
7. ABI 14.17.
8. Loading, `--language`, settings, packaging.
9. The checker and the replay-time language switch.
10. Docs, queue rows, tracker, `## As built`.

**Tests and controls**
- Parse rules against the games' examples. **Control**: an exact-match-only picker answers `en` for `pt-PT` when only `pt` is meant to match by subtag.
- A table of boundary numbers per language (0, 1, 2, 3, 4, 5, 10, 11, 12, 21, 22, 25, 100, 101, 111, 112, 1000000, 1.5). **Control**: the English rule applied to Russian disagrees at 21, and Arabic's `few` and `many` swap at 3 and 11.
- Fallback chain, key echo, one log line per key and language. **Control**: a second lookup adds none; another language adds one.
- Codec round trip byte for byte and an old scene unchanged. **Control**: the key is what is read back, not the literal. Undo and Play/Stop restore key and args.
- The drawn extent of a label grows with a longer language and returns with the old one; a stack makes room. **Control**: with no table the literal is drawn.
- Through the ABI: `setTextKey` changes what is shown; `setText` takes it back.
- The checker finds each of its five findings on a planted table and none on a clean one.
- A recorded run replays identically while a layer switches language and turns pseudo on mid-run. **Control**: a layer that changes something the hash sees at the same tick does diverge.

**Owner decisions** (the simplest choice that does not close the other door; all recorded in the [local testing queue](../../2026-12-05-local-testing-queue.md), section 5)
- The convention is `assets/lang/` when its `en.json` is in the engine's format; a manifest `"Strings"` names another folder.
- `es fr it pt` answer `many` for exact millions, as CLDR does; a table without that form uses `other`, and the checker does not ask for it.
- `pt` uses one rule (zero and one are `one`), for `pt-PT` too.
- An unknown language uses the English rule.
- A run that does not read live input starts in `en`, not the system language.
- A game whose named strings folder does not load stops at startup, as its font table does.
- `setText` clears the key.

**Not built**: keys on `UIToggleComponent` and world text, the Android and Apple language queries, locale number and date formatting, ordinal plurals, PO import, a language list in the editor, and fonts, shaping, direction and CJK breaking (HU5).
