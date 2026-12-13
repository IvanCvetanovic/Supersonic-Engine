#!/usr/bin/env python3
"""Semantic mutants for the S12 review and fix pass (docs/planning/2026-12-13-s12-mutants/).

Each mutant is ONE defect, an exact-string replacement in one file of a scratch worktree. For each one: the replacement must match exactly once,
the suites that can see the file are rebuilt and run (from the tree root), the verdict is recorded and the change is saved as a patch:
  caught     a suite failed, crashed or timed out (`by` names the first)
  survived   every suite passed: a finding (a test is written, or the mutant is shown equivalent in the README)
  no-build   the mutant did not compile
  bad-match  the old text was not found exactly once (the mutant list is wrong)

usage: mutants.py --tree /tmp/w1-mut-s12 --build /tmp/w1-mut-s12/build --out DIR --log mutants.jsonl [--only ID,ID] [--list]
"""
import argparse, json, os, subprocess, sys, time

S = {
    'pads': 'src/core/PadSlots.cpp',
    'rumble': 'src/core/PadRumble.cpp',
    'input': 'src/core/Input.cpp',
    'map': 'src/core/InputMap.cpp',
    'names': 'src/core/InputNames.cpp',
    'rec': 'src/core/InputRecording.cpp',
    'script': 'src/core/ScriptEngine.cpp',
    'play': 'src/core/PlayMode.cpp',
    'panel': 'src/editor/InputMapPanel.cpp',
    'json': 'src/core/Json.hpp',
}
SUITES = {
    'src/core/PadSlots.cpp': ['test_pads'],
    'src/core/PadRumble.cpp': ['test_pads'],
    'src/core/InputMap.cpp': ['test_inputmap', 'test_input', 'test_gameruntime'],
    'src/core/InputNames.cpp': ['test_inputmap', 'test_input'],
    'src/core/Input.cpp': ['test_input', 'test_pads', 'test_inputmap', 'test_replay', 'test_scripts'],
    'src/core/InputRecording.cpp': ['test_replay', 'test_input', 'test_pads'],
    'src/core/ScriptEngine.cpp': ['test_pads', 'test_scripts', 'test_scriptabi'],
    'src/core/PlayMode.cpp': ['test_pads'],
    'src/editor/InputMapPanel.cpp': ['test_inputmap'],
    'src/core/Json.hpp': ['test_json', 'test_inputmap'],
}

# (id, file, old, new, what it breaks)
M = [
 # --- PadIdentities (S12 review: same-model pads keep their slots when an earlier one is unplugged)
 ('PI1', 'pads', 'if (guids[i] != nullptr && entry.present && entry.guid == guids[i]) {', 'if (guids[i] != nullptr && entry.present) {',
  'a different model under the same device id inherits the identity of the one that was there'),
 ('PI2', 'pads', 'if (guids[i] == nullptr || kept[i]) continue;', 'if (guids[i] == nullptr) continue;',
  'a device that is still here is given an ordinal again, as if it were a newcomer'),
 ('PI3', 'pads', 'if (m_entries[other].present && m_entries[other].ordinal == ordinal && m_entries[other].guid == guids[i]) {', 'if (m_entries[other].present && m_entries[other].ordinal == ordinal) {',
  'a newcomer\'s ordinal is counted against every model, not its own'),
 ('PI4', 'pads', '    hash ^= static_cast<uint32_t>(ordinal) * 0x9E3779B1u;\n', '',
  'two pads of one model have one identity'),
 ('PI5', 'pads', 'identity[i] = m_entries[i].present ? identityOf(m_entries[i].guid, m_entries[i].ordinal) : -1;', 'identity[i] = m_entries[i].present ? identityOf(m_entries[i].guid, m_entries[i].ordinal) : 0;',
  'an empty device id has the identity of a pad'),
 ('PI6', 'pads', '        } else {\n            entry.present = false;\n        }', '        }',
  'a device that went away is still present, so its ordinal is never freed'),
 ('PI7', 'pads', 'int ordinal = 0;\n        for (bool taken = true; taken;) {', 'int ordinal = i;\n        for (bool taken = true; taken;) {',
  'a newcomer starts at its device id and not at the lowest free ordinal'),
 ('PI8', 'pads', 'hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;', 'hash = (hash ^ static_cast<uint8_t>(c));',
  'the model\'s name is hashed without the multiply: two names with the same bytes in another order meet'),
 # --- PadRumble: a refused command is asked again, a few times (S12 review)
 ('RF1', 'rumble', 'if (entry.refusals < kMaxAttempts) entry.sent = entry.before;', 'entry.sent = entry.before;',
  'a device that never takes a command is asked at every pump for ever'),
 ('RF2', 'rumble', 'if (entry.refusals < kMaxAttempts) entry.sent = entry.before;', 'if (entry.refusals <= kMaxAttempts) entry.sent = entry.before;',
  'one attempt too many before it is let go'),
 ('RF3', 'rumble', 'entry.refusedCommand = entry.sent;', '',
  'the command that was refused is not remembered: a retry cannot tell itself from a new command'),
 ('RF4', 'rumble', '    ++entry.refusals;\n', '',
  'a refusal is not counted'),
 ('RF5', 'rumble', 'if (entry.refusals > 0 && wanted != entry.refusedCommand) entry.refusals = 0;', '',
  'a different command inherits the attempts the last one used up'),
 ('RF6', 'rumble', '            entry.before = entry.sent;\n', '',
  'the device\'s state before a command is not kept: a refusal puts back the wrong one'),
 ('RF7', 'rumble', '            entry.refusals = 0;   // (`before` needs no reset', '            /* refusals kept */   // (`before` needs no reset',
  'a pad that goes and comes back keeps the attempts the old one used up'),
 ('RF8', 'rumble', 'if (entry.refusals > 0 && wanted != entry.refusedCommand) entry.refusals = 0;', 'if (entry.refusals > 0 && wanted == entry.refusedCommand) entry.refusals = 0;',
  'the same command asked again resets its own count, so it is never given up'),
 ('RF9', 'input', 'if (!sink.setMotors(slot, commands[slot].low, commands[slot].high)) g_rumble.Refused(slot);', 'sink.setMotors(slot, commands[slot].low, commands[slot].high);',
  'the pump does not tell PadRumble when the device refused'),
 ('RF10', 'input', 'if (!sink.setMotors(slot, commands[slot].low, commands[slot].high)) g_rumble.Refused(slot);', 'if (sink.setMotors(slot, commands[slot].low, commands[slot].high)) g_rumble.Refused(slot);',
  'the pump reports a refusal for a command the device took'),
 # --- Input: the Bind* calls, the code-bound registry, ApplyMapKeepingBinds
 ('BD1', 'input', '    if (std::find(list.begin(), list.end(), source) != list.end()) return;\n    list.push_back(source);', '    list.push_back(source);',
  'a Bind call made twice adds the source twice (an axis then reads twice what it should)'),
 ('BD2', 'input', 'if (g_recordCodeBinds) g_codeBound.push_back(CodeBound{forAxis, name, source});', 'g_codeBound.push_back(CodeBound{forAxis, name, source});',
  'the engine\'s own default bindings are remembered as the game code\'s'),
 ('BD3', 'input', 'if (g_recordCodeBinds) g_codeBound.push_back(CodeBound{forAxis, name, source});', '',
  'what the code binds is not remembered as the code\'s'),
 ('BD4', 'input', 'return it == table.end() || std::find(it->second.begin(), it->second.end(), bound.source) == it->second.end();', 'return it == table.end() || std::find(it->second.begin(), it->second.end(), bound.source) != it->second.end();',
  'ApplyMap keeps the registry entries the new map dropped and drops the ones it kept'),
 ('BD5', 'input', '    std::erase_if(g_codeBound, [](const CodeBound& bound) {', '    if (false) std::erase_if(g_codeBound, [](const CodeBound& bound) {',
  'ApplyMap never drops a source from the registry: one the player removed is still the code\'s'),
 ('BD6', 'input', 'if (!sameStickProcessing(g_sticks[i], next)) g_stickByCode[i] = false;', 'g_stickByCode[i] = false;',
  'applying a map that hands the code\'s stick back makes it the player\'s'),
 ('BD7', 'input', 'if (!sameStickProcessing(g_sticks[i], next)) g_stickByCode[i] = false;', '',
  'applying a map with another stick leaves the stick marked as the code\'s'),
 ('BD8', 'input', 'return a.shape == b.shape && a.deadzone == b.deadzone && a.saturation == b.saturation && a.exponent == b.exponent;', 'return a.shape == b.shape && a.deadzone == b.deadzone && a.saturation == b.saturation;',
  'a stick whose curve differs is the same stick'),
 ('BD9', 'input', 'if (std::find(list.begin(), list.end(), bound.source) == list.end()) list.push_back(bound.source);', 'list.push_back(bound.source);',
  'ApplyMapKeepingBinds adds a code-bound source the map already has a second time'),
 ('BD24', 'input', 'if (!known) g_codeBound.push_back(bound);', 'g_codeBound.push_back(bound);',
  'ApplyMapKeepingBinds lists a source the registry already has again, at every reset'),
 ('BD10', 'input', '        if (!known) g_codeBound.push_back(bound);\n', '',
  'ApplyMapKeepingBinds binds the code\'s sources again and forgets they are the code\'s'),
 ('BD11', 'input', '        if (!byCode[i]) continue;\n        g_sticks[i] = sticks[i];', '        if (byCode[i]) continue;\n        g_sticks[i] = sticks[i];',
  'ApplyMapKeepingBinds puts back the sticks the code did not set'),
 ('BD12', 'input', '        g_sticks[i] = sticks[i];\n        g_stickByCode[i] = true;', '        g_sticks[i] = sticks[i];',
  'a stick put back after a keep is no longer marked as the code\'s'),
 ('BD13', 'input', 'bool Input::ApplyMapKeepingBinds(const InputMap& map) {\n    if (g_replayingTick) return false;\n', 'bool Input::ApplyMapKeepingBinds(const InputMap& map) {\n',
  'the early replay refusal of ApplyMapKeepingBinds (equivalent: ApplyMap refuses the same way and nothing has changed by then)'),
 ('BD14', 'input', '        ~Unrecorded() { g_recordCodeBinds = true; }', '        ~Unrecorded() {}',
  'after the defaults are loaded no later Bind call is remembered'),
 ('BD15', 'input', '    g_codeBound.clear();\n', '',
  'ClearBindings leaves the code\'s registry standing over an empty table'),
 ('BD16', 'input', '    g_stickByCode[0] = g_stickByCode[1] = false;\n', '',
  'ClearBindings leaves the sticks marked as the code\'s'),
 ('BD17', 'input', 'if (g_recordCodeBinds) g_stickByCode[index] = true;', '',
  'SetStickProcessing is not remembered as the code\'s'),
 ('BD18', 'input', '        const auto& table = bound.forAxis ? g_axes : g_actions;', '        const auto& table = bound.forAxis ? g_actions : g_axes;',
  'ApplyMap looks for an axis\'s source among the actions'),
 ('BD19', 'input', 'if (bound.forAxis == forAxis && bound.name == name) binding.sources.push_back(bound.source);', 'if (bound.forAxis == forAxis) binding.sources.push_back(bound.source);',
  'CodeBoundMap puts every source of the list under every name'),
 ('BD20', 'input', 'if (!binding.sources.empty()) out.push_back(std::move(binding));', 'out.push_back(std::move(binding));',
  'CodeBoundMap lists the names that have nothing the code added'),
 ('BD21', 'input', 'if (!InputMap::IsPlainName(action) || !keyInRange(key)) return;', 'if (!keyInRange(key)) return;',
  'BindActionKey takes a name with a line break'),
 ('BD22', 'input', 'if (!InputMap::IsPlainName(axis)) return;\n    addCodeSource(true, axis, makeSource(InputSource::Kind::KeyPair', 'addCodeSource(true, axis, makeSource(InputSource::Kind::KeyPair',
  'BindAxisKeys takes a name with a line break'),
 ('BD23', 'input', 'if (binding.name.empty() || !InputMap::IsPlainName(binding.name)) continue;', 'if (binding.name.empty()) continue;',
  'ApplyMap adopts a name with a line break'),
 # --- Input: the processing the widened bit-for-bit sweep guards
 ('IN31', 'input', 'if (magnitude <= settings.deadzone) return 0.0f;\n        float scaled', 'if (magnitude <= settings.deadzone || magnitude > 1.0f) return 0.0f;\n        float scaled',
  'a stick reading past full deflection (an overshoot a driver reports) is dropped to zero and not held at full'),
 ('IN32', 'input', 'if (magnitude <= settings.deadzone) return 0.0f;\n        float scaled', 'if (magnitude != magnitude) return 1.0f;\n        if (magnitude <= settings.deadzone) return 0.0f;\n        float scaled',
  'an axial stick reading NaN is full deflection and not what it always was (nothing)'),
 ('IN33', 'input', 'return value < 0.0f ? -scaled : scaled;', 'return value <= 0.0f ? -scaled : scaled;',
  'a stick at -0.0 reads a negative zero (equivalent: a value of zero is inside every dead zone and has returned before this line)'),
 ('IN34', 'input', 'if (magnitude <= settings.deadzone) return 0.0f;\n        float scaled', 'if (!(magnitude > settings.deadzone)) return 0.0f;\n        float scaled',
  'an axial stick reading NaN is 0 here and NaN as it always was (equivalent: GetAxis and an action threshold treat NaN as nothing, so every binding reads the same)'),
 ('IN35', 'input', 'return (pad.axes[padAxis] + 1.0f) * 0.5f;', 'return std::clamp((pad.axes[padAxis] + 1.0f) * 0.5f, 0.0f, 1.0f);',
  'a trigger that reads past its range is clamped (equivalent for every binding: GetAxis clamps its result and a threshold is at most 1; only Input::PadAxisValue differs)'),
 # --- InputMap file: names, text size, repeated keys, the float range
 ('IP1', 'map', '(byte < 0x20 && byte != \'\\t\') || byte == 0x7f', 'byte < 0x20 || byte == 0x7f',
  'a tab in a name is refused'),
 ('IP2', 'map', '(byte < 0x20 && byte != \'\\t\') || byte == 0x7f', '(byte < 0x20 && byte != \'\\t\')',
  'DEL (0x7f) is a plain character in a name'),
 ('IP3', 'map', '(byte < 0x20 && byte != \'\\t\') || byte == 0x7f', '(byte < 0x20 && byte != \'\\t\' && byte != \'\\r\') || byte == 0x7f',
  'a carriage return is a plain character in a name'),
 ('IP4', 'map', 'if (!InputMap::IsPlainName(binding.name)) {', 'if (false) {',
  'a file with a line break in a name is read'),
 ('IP5', 'map', 'if (text.size() > kMaxTextBytes) {', 'if (text.size() >= kMaxTextBytes) {',
  'a text of exactly the limit is refused'),
 ('IP6', 'map', 'if (text.size() > kMaxTextBytes) {', 'if (false) {',
  'Parse takes a text of any size'),
 ('IP7', 'map', 'if (!sizeError && size > kMaxTextBytes) {', 'if (false) {',
  'Load reads a file of any size before Parse refuses it'),
 ('IP8', 'map', 'if (!Json::ParseStrict(text, root, jsonError)) {', 'if (!Json::Parse(text, root, jsonError)) {',
  'a member said twice in one object is read, the last one winning'),
 ('IP9', 'map', 'if (narrowed < lo || narrowed > hi) {', 'if (value < lo || value > hi) {',
  'a dead zone of 0.95 (as a double, above the float) is refused, and so is the file Save wrote for it'),
 ('IP10', 'map', 'const float narrowed = static_cast<float>(std::clamp(value, -1.0e30, 1.0e30));', 'const float narrowed = static_cast<float>(value);',
  'a number past the float range is converted without the clamp (undefined, so on x86 an infinity that is then refused: equivalent)'),
 ('JS1', 'json', 'if (m_refuseRepeatedKeys && obj.find(key) != obj.end()) {', 'if (obj.find(key) != obj.end()) {',
  'Json::Parse refuses a repeated key too'),
 ('JS2', 'json', 'if (m_refuseRepeatedKeys && obj.find(key) != obj.end()) {', 'if (m_refuseRepeatedKeys && false) {',
  'ParseStrict accepts a repeated key'),
 ('JS3', 'json', '    Parser parser(text, true);', '    Parser parser(text, false);',
  'ParseStrict is Parse'),
 ('JS4', 'json', 'return fail("the key \\"" + key + "\\" is given twice in one object");', 'return fail("is given twice in one object");',
  'the refusal does not name the key'),
 # --- InputMap: what a controls screen saves (playersControls) and Reset
 ('PC1', 'map', 'if (binding->sources.empty() && !find(base, from.name)) list.erase(binding);', 'if (binding->sources.empty()) list.erase(binding);',
  'a name the authored map has, that the player emptied, is dropped from what is saved'),
 ('PC2', 'map', 'if (binding->sources.empty() && !find(base, from.name)) list.erase(binding);', '',
  'a name only the code has stays in what is saved, empty'),
 ('PC3', 'map', 'if (at != binding->sources.end()) binding->sources.erase(at);', '',
  'the sources the code added are saved as the player\'s'),
 ('PC4', 'map', '        if (Input::StickSetByCode(stick)) {\n            live.sticks[i] = authored.sticks[i];', '        if (Input::StickSetByCode(stick)) {',
  'a stick the code set is saved as the player\'s'),
 ('PC5', 'map', 'if (Input::StickSetByCode(stick)) {', 'if (!Input::StickSetByCode(stick)) {',
  'the stick the code did NOT set is treated as the code\'s'),
 ('PC6', 'map', 'const InputMap diff = playersControls(g_authored).DiffAgainst(g_authored);', 'const InputMap diff = Input::CurrentMap().DiffAgainst(g_authored);',
  'Save writes the live map, the code\'s sources and all'),
 ('PC7', 'map', 'if (!Input::ApplyMapKeepingBinds(g_authored)) {', 'if (!Input::ApplyMap(g_authored)) {',
  'Reset loses what the code bound'),
 ('PC8', 'map', 'return a.shape == b.shape && a.deadzone == b.deadzone && a.saturation == b.saturation && a.exponent == b.exponent;\n}\n\n// The live', 'return a.shape == b.shape && a.deadzone == b.deadzone && a.saturation == b.saturation;\n}\n\n// The live',
  'a stick that differs only in its curve is seen as the default'),
 ('PC9', 'map', 'sameStickSettings(live.sticks[i], StickProcessing{}) && !sameStickSettings(authored.sticks[i], StickProcessing{})', 'sameStickSettings(live.sticks[i], StickProcessing{}) || !sameStickSettings(authored.sticks[i], StickProcessing{})',
  'the warning that a stick cannot be put back to default is given for every stick (log text only)'),
 # --- InputMap: Atoms, the conflicts, ConflictIndex
 ('AT1', 'map', 'if (id >= 0) items[count++] = {type, id, pad};', 'if (id > 0) items[count++] = {type, id, pad};',
  'input number 0 (a key or pad button numbered 0) listens to nothing'),
 ('AT2', 'map', 'bool samePadOrAny(int a, int b) { return a == Pad::kAnyPad || b == Pad::kAnyPad || a == b; }', 'bool samePadOrAny(int a, int b) { return a == b; }',
  'a source for any pad does not conflict with one for pad 2'),
 ('AT3', 'map', 'if (wanted.items[i].type == mine.items[j].type && wanted.items[i].id == mine.items[j].id &&', 'if (wanted.items[i].id == mine.items[j].id &&',
  'a key and a pad button with the same number conflict'),
 ('AT4', 'map', 'if (wanted.count == 0) return out;\n    conflictsIn(actions', 'conflictsIn(actions',
  'Conflicts answers a source with no input without the early return (equivalent: the loops find nothing)'),
 ('CI1', 'map', 'if (!have) bucket.push_back({order, atoms.items[i].pad});', 'bucket.push_back({order, atoms.items[i].pad});',
  'the index keeps a binding\'s repeated input more than once (equivalent: Of() merges by order; only memory)'),
 ('CI2', 'map', '    std::sort(orders.begin(), orders.end());\n', '',
  'the index answers in bucket order and not in the map\'s order'),
 ('CI3', 'map', '    orders.erase(std::unique(orders.begin(), orders.end()), orders.end());\n', '',
  'the index does not merge repeated orders (equivalent: the name check below does)'),
 ('CI4', 'map', 'if (samePadOrAny(wanted.items[i].pad, entry.pad)) orders.push_back(entry.order);', 'orders.push_back(entry.order);',
  'the index ignores the pad: pad 1 and pad 2 on one button conflict'),
 ('CI5', 'map', 'if (name == exceptName || std::find(out.begin(), out.end(), name) != out.end()) continue;', 'if (name == exceptName) continue;',
  'an action and an axis of one name are listed twice'),
 ('CI6', 'map', 'if (name == exceptName || std::find(out.begin(), out.end(), name) != out.end()) continue;', 'if (std::find(out.begin(), out.end(), name) != out.end()) continue;',
  'the binding that asks is told it conflicts with itself'),
 ('CI7', 'map', '    add(map.actions);\n    add(map.axes);', '    add(map.axes);\n    add(map.actions);',
  'the index lists the axes before the actions'),
 ('CI8', 'map', 'return (static_cast<std::uint64_t>(atom.type) << 32) | static_cast<std::uint32_t>(atom.id);', 'return static_cast<std::uint32_t>(atom.id);',
  'the index\'s key forgets the kind of input: a key and a mouse button of one number meet'),
 ('CI9', 'map', 'const std::uint32_t order = static_cast<std::uint32_t>(m_names.size());\n            m_names.push_back(binding.name);', 'const std::uint32_t order = 0;\n            m_names.push_back(binding.name);',
  'every binding has the order of the first'),
 # --- the panel's model (S12 review: listen guards, Open, Revert)
 ('PN1', 'panel', 'if (heard.kind == InputSource::Kind::MouseButton && pointerOverPanel) {', 'if (false) {',
  'a mouse click on the panel\'s own buttons is bound as the control that was wanted'),
 ('PN2', 'panel', "            Input::BeginListening(m_listenFilter);   // the same listen again: what is held now (this click) is ignored until it is let go\n", '',
  'a click on the panel leaves the panel showing a listen that Input is no longer running'),
 ('PN3', 'panel', 'list[m_listenBinding].name == m_listenName &&', 'true &&',
  'a listen binds to whatever is now at its binding\'s index'),
 ('PN4', 'panel', 'list[m_listenBinding].sources[static_cast<std::size_t>(m_listenSource)] == m_listenWas));', 'true));',
  'a listen binds to whatever is now at its source\'s index'),
 ('PN5', 'panel', 'if (m_dirty && !m_path.empty()) {', 'if (false) {',
  'opening a file throws away the unsaved edits of the one that is open'),
 ('PN6', 'panel', '        if (path == m_path) {\n            m_open = true;\n            return true;', '        if (path == m_path) {\n            return true;',
  'opening the same file again does not show the window'),
 ('PN7', 'panel', '        if (path == m_path) {', '        if (path != m_path) {',
  'another file is shown in place of the unsaved one, and the same one is refused'),
 ('PN8', 'panel', 'm_listenName = list[bindingIndex].name;', '',
  'the listen does not remember which binding it was armed for'),
 ('PN9', 'panel', 'm_listenWas = sourceIndex >= 0 ? list[bindingIndex].sources[static_cast<std::size_t>(sourceIndex)] : InputSource{};', 'm_listenWas = InputSource{};',
  'the listen does not remember which source it was armed for'),
 ('PN10', 'panel', 'if (bindingIndex >= list.size() || sourceIndex < -1 ||', 'if (sourceIndex < -1 ||',
  'a listen on a binding that is not there is armed (and reads past the list)'),
 ('PN11', 'panel', '(sourceIndex >= 0 && static_cast<std::size_t>(sourceIndex) >= list[bindingIndex].sources.size())) {', '(sourceIndex >= 0 && static_cast<std::size_t>(sourceIndex) > list[bindingIndex].sources.size())) {',
  'a listen on the source one past the last is armed'),
 ('PN12', 'panel', '    CancelListen();\n    list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));', '    list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));',
  'removing a binding leaves a listen armed over the list that moved'),
 ('PN13', 'panel', '    CancelListen();\n    std::vector<InputSource>& sources = list[bindingIndex].sources;', '    std::vector<InputSource>& sources = list[bindingIndex].sources;',
  'removing a source leaves a listen armed over the list that moved'),
 ('PN14', 'panel', '        CancelListen();\n        list.push_back(InputBinding{name, {}});', '        list.push_back(InputBinding{name, {}});',
  'adding a binding leaves a listen armed'),
 ('PN15', 'panel', 'list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));\n    m_dirty = true;', 'list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));',
  'removing a binding does not mark the copy as changed'),
 ('PN16', 'panel', 'sources.erase(sources.begin() + static_cast<std::ptrdiff_t>(sourceIndex));\n    m_dirty = true;', 'sources.erase(sources.begin() + static_cast<std::ptrdiff_t>(sourceIndex));',
  'removing a source does not mark the copy as changed'),
 ('PN17', 'panel', 'list.push_back(InputBinding{name, {}});\n        m_dirty = true;', 'list.push_back(InputBinding{name, {}});',
  'adding a binding does not mark the copy as changed'),
 ('PN18', 'panel', 'else if (!InputMap::IsPlainName(name)) why =', 'else if (false) why =',
  'a new binding can have a line break in its name'),
 ('PN19', 'panel', 'else if (taken) why = "There is already a binding called " + name + ".";', 'else if (false) why = "There is already a binding called " + name + ".";',
  'a binding is added under a name the list has'),
 ('PN20', 'panel', '    CancelListen();\n    m_working = reloaded;\n    m_changedOnDisk = false;\n}\n\nbool InputMapPanel::Reload', '    m_working = reloaded;\n    m_changedOnDisk = false;\n}\n\nbool InputMapPanel::Reload',
  'a file reloaded from disk leaves a listen armed over the replaced map'),
 ('PN21', 'panel', 'if (bindingIndex >= list.size() || sourceIndex < -1 ||', 'if (bindingIndex >= list.size() ||',
  'a listen on source -2 is armed'),
 ('PN22', 'panel', 'if (index >= list.size()) return false;\n    CancelListen();', 'if (index > list.size()) return false;\n    CancelListen();',
  'RemoveBinding of the index one past the last erases the end'),
 ('PN23', 'panel', 'm_pointerOver = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);', 'm_pointerOver = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);',
  'a click on a button of the panel is not seen as over the panel while the button is held'),
 ('PN24', 'panel', 'm_pointerOver = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);', 'm_pointerOver = false;',
  'the panel never knows the pointer is over it'),
 ('PN25', 'panel', 'const std::string why = Pump(m_pointerOver);', 'const std::string why = Pump();',
  'the frame does not hand the pointer to the pump'),
 ('PN26', 'panel', 'const std::vector<std::string> clashes = conflicts.Of(source, binding.name);', 'const std::vector<std::string> clashes = conflicts.Of(source, std::string());',
  'a source is shown as also used by the binding it is in'),

]

def run(cmd, cwd, timeout):
    try:
        r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout)
        return r.returncode, r.stdout + r.stderr
    except subprocess.TimeoutExpired:
        return 124, 'timeout'

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--tree', required=True); ap.add_argument('--build', required=True)
    ap.add_argument('--out', required=True); ap.add_argument('--log', required=True)
    ap.add_argument('--only'); ap.add_argument('--list', action='store_true'); ap.add_argument('--jobs', default='4')
    a = ap.parse_args()
    if a.list:
        for i, f, o, n, w in M: print(f'{i:5} {S[f]}: {w}')
        print(len(M), 'mutants'); return
    os.makedirs(a.out, exist_ok=True)
    done = set()
    if os.path.exists(a.log):
        for line in open(a.log):
            try: done.add(json.loads(line)['id'])
            except Exception: pass
    only = set(a.only.split(',')) if a.only else None
    for ident, f, old, new, what in M:
        if only and ident not in only: continue
        if ident in done and not only: continue
        path = S[f]; full = os.path.join(a.tree, path)
        original = open(full).read()
        started = time.time()
        if original.count(old) != 1:
            rec = {'id': ident, 'file': path, 'what': what, 'verdict': 'bad-match', 'by': f'{original.count(old)} matches', 'seconds': 0}
        else:
            open(full, 'w').write(original.replace(old, new))
            verdict, why = 'survived', ''
            try:
                rc, out = run(['git', '-C', a.tree, 'diff', '-U3', '--', path], a.tree, 60)
                open(os.path.join(a.out, ident + '.patch'), 'w').write(out)
                rc, out = run(['ninja', '-C', a.build, '-j' + a.jobs] + SUITES[path], a.tree, 1500)
                if rc != 0:
                    verdict, why = 'no-build', [l for l in out.split('\n') if 'error' in l][:2]
                else:
                    for suite in SUITES[path]:
                        rc, out = run([os.path.join(a.build, 'tests', suite)], a.tree, 240)
                        if rc != 0:
                            tail = [l for l in out.split('\n') if 'FAIL' in l or 'fail' in l][:1]
                            verdict, why = 'caught', suite + (' (timeout)' if rc == 124 else '') + (' ' + tail[0].strip()[:110] if tail else '')
                            break
            finally:
                open(full, 'w').write(original)
            rec = {'id': ident, 'file': path, 'what': what, 'verdict': verdict, 'by': why, 'seconds': round(time.time() - started, 1)}
        with open(a.log, 'a') as fh: fh.write(json.dumps(rec) + '\n')
        print(json.dumps(rec), flush=True)

main()
