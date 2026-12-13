#!/usr/bin/env python3
"""Semantic mutants for S12 (docs/planning/2026-12-12-s12-mutants/).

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
}

# (id, file, old, new, what it breaks)
M = [
 # --- PadSlots: the four sticky slots
 ('PS1', 'pads', 'if (last >= 0 && last < Pad::kMaxPads && m_ids[last] < 0) slot = last;', 'if (last >= 0 && last < Pad::kMaxPads) slot = last;',
  'a returning pad takes its remembered slot even when another pad holds it'),
 ('PS2', 'pads', 'm_memoryNext = (m_memoryNext + 1) % kRemembered;', 'm_memoryNext = 0;',
  'the memory ring never advances: the same entry is overwritten, so only the last pad is remembered'),
 ('PS3', 'pads', 'if (pass == 0) {', 'if (pass == 1) {',
  'the passes swap: list order, not a remembered slot, decides who gets which slot'),
 ('PS4', 'pads', 'if (id >= 0 && !present(id)) id = -1;', 'if (id >= 0 && present(id)) id = -1;',
  'a pad is freed while it is still there'),
 ('PS5', 'pads', 'if (m_ids[s] >= 0) mask |= 1u << s;', 'if (m_ids[s] >= 0) mask |= 1u << (Pad::kMaxPads - 1 - s);',
  'the connected mask is mirrored'),
 ('PS6', 'pads', '    if (id < 0) return -1;\n    for (int s = 0; s < Pad::kMaxPads; ++s) {\n        if (m_ids[s] == id) return s;', '    for (int s = 0; s < Pad::kMaxPads; ++s) {\n        if (m_ids[s] == id) return s;',
  'SlotOf(-1) finds the first empty slot'),
 ('PS7', 'pads', 'entry.slot = slot;\n            return;', 'entry.slot = slot;',
  'remember() does not stop at the entry it found: the ring fills with copies of one pad'),
 # --- PadRumble
 ('PR1', 'rumble', 'high = std::clamp(high, 0.0f, 1.0f);', 'high = std::clamp(high, 0.0f, 2.0f);',
  'the high motor is not held to 1'),
 ('PR2', 'rumble', 'entry.remaining = static_cast<double>(std::min(seconds, kMaxSeconds));', 'entry.remaining = static_cast<double>(seconds);',
  'a request is not capped at ten seconds'),
 ('PR3', 'rumble', '            } else if (focused) {\n                entry.remaining -= elapsed;', '            } else {\n                entry.remaining -= elapsed;',
  'the countdown runs while the window is unfocused'),
 ('PR4', 'rumble', '            entry.sent = RumbleCommand{};\n            continue;', '            continue;',
  'what was sent to a slot is kept when its pad goes: the next pad there starts from the old command'),
 ('PR5', 'rumble', 'if (entry.remaining <= 0.0) {', 'if (entry.remaining < 0.0) {',
  'a request ends one Advance late'),
 ('PR6', 'rumble', 'const double elapsed = m_haveClock ? std::max(0.0, now - m_lastNow) : 0.0;', 'const double elapsed = m_haveClock ? now - m_lastNow : 0.0;',
  'a clock that steps back gives the countdowns time'),
 ('PR7', 'rumble', 'if (wanted != entry.sent) {', 'if (true) {',
  'every slot is reported changed on every Advance'),
 ('PR8', 'rumble', 'm_vibrateSeconds = std::min(seconds, kMaxSeconds);', 'm_vibrateSeconds = seconds;',
  'a vibrate is not capped at ten seconds'),
 ('PR9', 'rumble', 'strength = m_vibrateStrength;\n    m_vibratePending = false;', 'strength = m_vibrateStrength;',
  'a vibrate is delivered again and again'),
 ('PR10', 'rumble', 'm_vibratePending = false;\n        return;', 'return;',
  'a vibrate of zero strength does not take the earlier one away'),
 ('PR11', 'rumble', 'if (seconds <= 0.0f) return;', 'if (seconds < 0.0f) return;',
  'a request of zero seconds is a request'),
 ('PR12', 'rumble', '            if (!entry.started) {\n                // The countdown begins now, whenever the request was made.\n                entry.started = true;\n            } else if (focused) {',
  '            if (!entry.started) {\n                // The countdown begins now, whenever the request was made.\n                entry.started = true;\n                entry.remaining -= elapsed;\n            } else if (focused) {',
  'the first Advance after a request also spends the time since the last one'),
 # --- Input: stick and trigger processing, bindings, listening, ApplyMap, rumble
 ('IN1', 'input', 'return (pad.axes[padAxis] + 1.0f) * 0.5f;', 'return pad.axes[padAxis];',
  'a trigger is read raw (-1 at rest) and not 0 to 1'),
 ('IN2', 'input', 'if (settings.saturation < 1.0f && scaled > 1.0f) scaled = 1.0f;', 'if (scaled > 1.0f) scaled = 1.0f;',
  'the axial clamp is applied at the default saturation too'),
 ('IN3', 'input', 'if (!(length > settings.deadzone)) return 0.0f;', 'if (length < settings.deadzone) return 0.0f;',
  'a radial stick exactly at its dead zone (or at rest with a zero dead zone) divides by zero'),
 ('IN4', 'input', 'return (padAxis == xIndex ? x : y) / length * scaled;', 'return (padAxis == xIndex ? y : x) / length * scaled;',
  'the radial stick returns the other component'),
 ('IN5', 'input', 'if (!(p.saturation > p.deadzone && p.saturation <= 1.0f)) p.saturation = defaults.saturation;', 'if (!(p.saturation >= p.deadzone && p.saturation <= 1.0f)) p.saturation = defaults.saturation;',
  'a saturation equal to the dead zone is accepted (divides by zero)'),
 ('IN6', 'input', 'if (!(p.deadzone >= 0.0f && p.deadzone <= 0.95f)) p.deadzone = defaults.deadzone;', 'if (!(p.deadzone >= 0.0f && p.deadzone <= 1.0f)) p.deadzone = defaults.deadzone;',
  'a dead zone of 1 is accepted'),
 ('IN7', 'input', '    if (exponent == 2.0f) return magnitude * magnitude;\n', '',
  'the exponent 2 shortcut goes through the engine pow'),
 ('IN8', 'input', 'if (source.value > 0.0f ? value >= source.value : value <= source.value) down = true;', 'if (source.value > 0.0f ? value > source.value : value < source.value) down = true;',
  'an axis action needs to pass its threshold, not reach it'),
 ('IN9', 'input', 'if (state.pads[slot].connected) visit(state.pads[slot]);', 'visit(state.pads[slot]);',
  'a pad that is gone is still read'),
 ('IN10', 'input', 'if (std::fabs(value) > std::fabs(analog)) analog = value;', 'analog = value;',
  'the last pad wins an axis and not the one pushed hardest'),
 ('IN11', 'input', 'const float result = std::fabs(analog) > std::fabs(digital) ? analog : digital;', 'const float result = analog + digital;',
  'a key and a stick add up'),
 ('IN12', 'input', '    if (g_replayingTick) return g_replayPadMask;\n    uint32_t mask = 0;', '    uint32_t mask = 0;',
  'a replayed tick reads the machine\'s own pads'),
 ('IN13', 'input', '        g_listen.filter.padButtons = false;\n        g_listen.filter.padAxes = false;', '        g_listen.filter.padAxes = false;',
  'a slot that does not exist hears the pad buttons of every pad'),
 ('IN14', 'input', 'if (g_listen.filter.keys && now.keys[Key::Escape] && !g_listen.held.keys[Key::Escape]) {', 'if (g_listen.filter.keys && now.keys[Key::Escape]) {',
  'an Escape that was held when the listen started cancels it'),
 ('IN15', 'input', 'found = makeSource(InputSource::Kind::PadButton, button, -1, pad, 1.0f);', 'found = makeSource(InputSource::Kind::PadButton, button, -1, slot, 1.0f);',
  'listening on any pad binds the slot it heard and not any pad'),
 ('IN16', 'input', 'now.axisSign[slot][axis] * kListenThreshold', 'kListenThreshold',
  'a heard pad axis loses its direction'),
 ('IN17', 'input', '    if (g_replayingTick) return false;\n\n    std::unordered_map<std::string, SourceList> actions;', '    std::unordered_map<std::string, SourceList> actions;',
  'ApplyMap swaps the tables under a replay'),
 ('IN18', 'input', 'g_sticks[1] = sanitised(map.sticks[1]);', 'g_sticks[1] = sanitised(map.sticks[0]);',
  'the right stick takes the left stick\'s settings'),
 ('IN19', 'input', '    std::erase_if(g_tickRelease, goneName);\n', '',
  'a removed action keeps its release latch for the tick'),
 ('IN20', 'input', 'if (!forAxis && source.kind == InputSource::Kind::PadAxis) source.value = sanitisedThreshold(source.value);', '',
  'a threshold of zero or NaN is adopted from a map'),
 ('IN21', 'input', '(source.value != 0.0f && std::fabs(source.value) <= 1.0f)', '(std::fabs(source.value) <= 1.0f)',
  'an action\'s axis threshold of zero is bindable'),
 ('IN22', 'input', '    if (g_replayingTick || g_liveDevicesIgnored) return;\n    if (!PadCanRumble(slot)) return;', '    if (g_liveDevicesIgnored) return;\n    if (!PadCanRumble(slot)) return;',
  'a rumble asked in a replayed tick is played'),
 ('IN23', 'input', '    if (g_replayingTick || g_liveDevicesIgnored) return;\n    g_rumble.RequestVibrate(seconds, strength);', '    if (g_liveDevicesIgnored) return;\n    g_rumble.RequestVibrate(seconds, strength);',
  'a vibrate asked in a replayed tick is played'),
 ('IN24', 'input', 'return pad.connected && pad.canRumble;', 'return pad.connected;',
  'a pad with no motor takes a rumble request'),
 ('IN25', 'input', 'return g_rumble.Advance(nowSeconds, g_windowFocused, allowed, out);', 'return g_rumble.Advance(nowSeconds, true, allowed, out);',
  'rumble goes on while the window has lost focus'),
 ('IN26', 'input', 'if (TakeVibrate(seconds, strength) && g_windowFocused && sink.vibrate) sink.vibrate(seconds, strength);', 'if (g_windowFocused && TakeVibrate(seconds, strength) && sink.vibrate) sink.vibrate(seconds, strength);',
  'a vibrate asked while the window was away is kept and played when it comes back'),
 ('IN27', 'input', 'if (TakeVibrate(seconds, strength) && g_windowFocused && sink.vibrate) sink.vibrate(seconds, strength);', 'if (TakeVibrate(seconds, strength) && sink.vibrate) sink.vibrate(seconds, strength);',
  'a vibrate is played while the window is unfocused'),
 ('IN28', 'input', 'if (!(threshold == threshold) || threshold == 0.0f) return 0.5f;', 'if (!(threshold == threshold)) return 0.5f;',
  'BindActionPadAxis accepts a zero threshold'),
 # --- InputMap: parse, Overlay, DiffAgainst, Conflicts
 ('MP1', 'map', 'binding.sources = change.sources;', '(void)change;',
  'an override of a named binding is not applied'),
 ('MP2', 'map', 'if (!was || was->sources != binding.sources) out.push_back(binding);', 'if (!was) out.push_back(binding);',
  'DiffAgainst leaves out a changed binding and keeps only new ones'),
 ('MP3', 'map', 'if (a.shape != b.shape || a.deadzone != b.deadzone || a.saturation != b.saturation || a.exponent != b.exponent) result.sticks[i] = a;',
  'if (a.shape != b.shape || a.deadzone != b.deadzone || a.saturation != b.saturation) result.sticks[i] = a;',
  'DiffAgainst does not see a changed stick exponent'),
 ('MP4', 'map', 'if (s.shape != defaults.shape || s.deadzone != defaults.deadzone || s.saturation != defaults.saturation || s.exponent != defaults.exponent) {',
  'if (s.shape != defaults.shape || s.deadzone != defaults.deadzone || s.saturation != defaults.saturation) {',
  'Overlay does not apply a changed stick exponent'),
 ('MP5', 'map', 'const bool samePad = a.pad == Pad::kAnyPad || b.pad == Pad::kAnyPad || a.pad == b.pad;', 'const bool samePad = a.pad == b.pad;',
  'a source for any pad and a source for one pad are not a conflict'),
 ('MP6', 'map', 'case InputSource::Kind::PadAxis: add(3, source.a, source.pad); break;', 'case InputSource::Kind::PadAxis: add(2, source.a, source.pad); break;',
  'a pad axis conflicts with the pad button of the same index'),
 ('MP7', 'map', 'if (binding.name == exceptName || std::find(out.begin(), out.end(), binding.name) != out.end()) continue;', 'if (std::find(out.begin(), out.end(), binding.name) != out.end()) continue;',
  'the binding being changed conflicts with itself'),
 ('MP8', 'map', 'if (!optionalFloat(json, "Threshold", path, -1.0f, 1.0f, source.value, error)) return false;', 'if (!optionalFloat(json, "Threshold", path, -2.0f, 2.0f, source.value, error)) return false;',
  'a threshold outside -1 to 1 is read'),
 ('MP9', 'map', 'if (value != std::floor(value) || value < 0.0 || value >= Pad::kMaxPads) {', 'if (value != std::floor(value) || value < 0.0 || value > Pad::kMaxPads) {',
  'a pad slot 4 is read'),
 ('MP10', 'map', 'if (source.a < 0 && source.b < 0) {\n                error = at(path, "names neither a Positive nor a Negative key");', 'if (source.a < 0 && source.b < -1) {\n                error = at(path, "names neither a Positive nor a Negative key");',
  'a key pair that names no key is read'),
 ('MP11', 'map', "if (!onlyKeys(json, {\"Type\", \"Axis\", \"Threshold\", \"Pad\"}, path, error)) return false;", "if (!onlyKeys(json, {\"Type\", \"Axis\", \"Threshold\", \"Pad\", \"Scale\"}, path, error)) return false;",
  'an action\'s axis source accepts an axis\'s Scale key'),
 ('MP12', 'map', 'if (code != std::floor(code) || code < Key::Space || code > Key::Last) {', 'if (code < Key::Space || code > Key::Last) {',
  'a key code with a fraction is read'),
 ('MP13', 'map', 'case InputSource::Kind::PadButton: return "Pad " + button(source.a) + slot(source.pad);', 'case InputSource::Kind::PadButton: return "Pad " + button(source.a);',
  'the text of a pad button leaves its slot out'),
 ('MP14', 'map', 'const auto slot = [&](int pad) { return pad == Pad::kAnyPad ? std::string() : " (pad " + std::to_string(pad + 1) + ")"; };', 'const auto slot = [&](int pad) { return pad == Pad::kAnyPad ? std::string() : " (pad " + std::to_string(pad) + ")"; };',
  'the text names a pad by its slot number and not the player\'s number'),
 ('MP15', 'map', 'why = "that source is not a pair of keys";\n                    return false;\n                }\n                (part == SourcePart::Positive ? pair.a : pair.b) = heard.a;',
  'why = "that source is not a pair of keys";\n                    return false;\n                }\n                (part == SourcePart::Positive ? pair.b : pair.a) = heard.a;',
  'a heard key goes to the other side of the pair'),
 ('MP15b', 'map', 'why = "that source is not a pair of pad buttons";\n                    return false;\n                }\n                (part == SourcePart::Positive ? pair.a : pair.b) = heard.a;',
  'why = "that source is not a pair of pad buttons";\n                    return false;\n                }\n                (part == SourcePart::Positive ? pair.b : pair.a) = heard.a;',
  'a heard pad button goes to the other side of the pair'),
 ('MP16', 'map', 'if (sourceIndex >= 0 && static_cast<std::size_t>(sourceIndex) >= binding.sources.size()) {', 'if (sourceIndex >= 0 && static_cast<std::size_t>(sourceIndex) > binding.sources.size()) {',
  'a source index one past the end is taken'),
 # --- InputNames
 ('NM1', 'names', "if (c < '0' || c > '9') return false;", "if (c > '9') return false;",
  'a key spelled with a sign or a space is read as a number'),
 ('NM2', 'names', 'if (value < Key::Space || value > Key::Last) return false;', 'if (value < 0 || value > Key::Last) return false;',
  'a number below the first key is a key'),
 ('NM3', 'names', '{Pad::RightThumb, "RightThumb"},', '{Pad::RightThumb, "LeftThumb"},',
  'two pad buttons share a name'),
 ('NM4', 'names', '{3, "Button4"}, {4, "Button5"}', '{3, "Button5"}, {4, "Button5"}',
  'two mouse buttons share a name'),
 # --- InputRecording
 ('RC1', 'rec', 'if (tick.padMask != previousPads) {', 'if (tick.padMask != 0) {',
  'the pad mask is written on every tick a pad is there and not when it changes'),
 ('RC2', 'rec', 'if (tick.padMask != 0) needed = std::max(needed, 3);', '',
  'a recording with a pad is written as a version 2 file'),
 ('RC3', 'rec', 'mask >= (uint64_t{1} << Pad::kMaxPads)', 'mask > (uint64_t{1} << Pad::kMaxPads)',
  'a pad mask with the bit of a fifth slot is read'),
 ('RC4', 'rec', '                    if (fileVersion < 3) {\n                        return fail(lineNumber, "a \'pads\' segment', '                    if (false) {\n                        return fail(lineNumber, "a \'pads\' segment',
  'a version 2 file may carry a pads segment'),
 ('RC5', 'rec', 'hex(tick.padMask, tick.padMask <= 0xFu ? 1 : 8)', 'hex(tick.padMask, 8)',
  'a pad mask is always written with eight digits'),
 ('RC6', 'rec', 'previousPads = tick.padMask;', '',
  'the writer forgets the mask it wrote'),
 # --- Script ABI
 ('SC1', 'script', 'return Input::PadConnected(pad) ? 1 : 0;', 'return Input::IsGamepadConnected() ? 1 : 0;',
  'padConnected answers for any pad'),
 ('SC2', 'script', 'Input::Rumble(pad, low, high, seconds);', 'Input::Rumble(pad, high, low, seconds);',
  'rumble swaps the two motors'),
 ('SC3', 'script', 'Input::Vibrate(seconds, strength);', 'Input::Vibrate(strength, seconds);',
  'vibrate swaps its two arguments'),
 # --- PlayMode
 ('PL1', 'play', '        Input::StopRumble(-1);\n', '',
  'pausing play in the editor leaves the pad shaking'),
 ('PL2', 'play', '    Input::StopRumble(-1);                      // as Pause does: the play that asked for it is over (S12)\n', '',
  'stopping play in the editor leaves the pad shaking'),
 # --- Pad monitor (the pure half of the panel's Pads section) and Input::PadAxisValue
 ('IN29', 'input', 'return pad.connected ? processedPadAxis(pad, padAxis) : 0.0f;', 'return processedPadAxis(pad, padAxis);',
  'PadAxisValue reads the stale axes of a pad that is gone'),
 ('IN30', 'input', 'if (slot < 0 || slot >= Pad::kMaxPads || padAxis < 0 || padAxis >= Pad::AxisCount) return 0.0f;', 'if (slot < 0 || slot >= Pad::kMaxPads || padAxis < 0 || padAxis > Pad::AxisCount) return 0.0f;',
  'PadAxisValue reads one axis past the last'),
 ('PM1', 'panel', 'reading.raw = glm::vec2(pad.axes[x], pad.axes[x + 1]);', 'reading.raw = glm::vec2(pad.axes[x + 1], pad.axes[x]);',
  'the monitor draws the raw stick with its axes swapped'),
 ('PM2', 'panel', 'const int x = stick == Stick::Left ? Pad::LeftX : Pad::RightX;', 'const int x = stick == Stick::Left ? Pad::RightX : Pad::LeftX;',
  'the monitor shows the right stick under the left one\'s name'),
 ('PM3', 'panel', 'reading.inDeadzone = reading.processed.x == 0.0f && reading.processed.y == 0.0f;', 'reading.inDeadzone = reading.processed.x == 0.0f || reading.processed.y == 0.0f;',
  'a stick pushed along one axis only reads as inside its dead zone'),
 ('PM4', 'panel', 'reading.radial = settings.shape == StickProcessing::Shape::Radial;', 'reading.radial = settings.shape != StickProcessing::Shape::Radial;',
  'the ring is drawn in the wrong shape'),
 ('PM5', 'panel', '        if (!text.empty()) text += ", ";\n', '',
  'the held buttons run together without a separator'),
 ('PM6', 'panel', '    if (!pad.connected) return "no pad";\n    std::string text;', '    std::string text;',
  'an empty slot is described as having no button held'),
 ('PM7', 'panel', 'reading.deadzone = settings.deadzone;', 'reading.deadzone = 0.18f;',
  'the ring is always the default size'),
 # --- Editor panel model
 ('EP1', 'panel', 'if (!m_open || path != m_path) return;', 'if (!m_open) return;',
  'a change to another file reloads this one'),
 ('EP2', 'panel', '    if (m_dirty) {\n        m_changedOnDisk = true;\n        return;', '    if (false) {\n        m_changedOnDisk = true;\n        return;',
  'a file changed on disk replaces the player\'s unsaved edits'),
 ('EP3', 'panel', '    m_onDisk = m_working;\n    m_dirty = false;\n    m_changedOnDisk = false;\n    if (m_watcher) m_watcher->Acknowledge(m_path);', '    m_dirty = false;\n    m_changedOnDisk = false;\n    if (m_watcher) m_watcher->Acknowledge(m_path);',
  'Save does not move the on-disk copy'),
 ('EP4', 'panel', '        m_dirty = true;\n        return {};', '        return {};',
  'an adopted source does not mark the map changed'),
 ('EP5', 'panel', '    if (!Input::Listening()) m_listening = false;', '',
  'a listen that Escape ended is still shown as listening'),
 ('EP6', 'panel', '    if (m_watcher) m_watcher->Watch(path);', '',
  'the opened file is not watched'),
 ('EP7', 'panel', 'filter.mouseButtons = !isAxis;', 'filter.mouseButtons = true;',
  'an axis listens to the mouse buttons'),
 ('EP8', 'panel', 'void InputMapPanel::Close() {\n    CancelListen();', 'void InputMapPanel::Close() {',
  'closing the panel leaves the listen armed'),
 ('EP9', 'panel', '    if (!InputMap::Load(m_path, reloaded, error)) return false;\n    CancelListen();', '    if (!InputMap::Load(m_path, reloaded, error)) return false;',
  'a reload leaves a listen armed over the replaced map'),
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
