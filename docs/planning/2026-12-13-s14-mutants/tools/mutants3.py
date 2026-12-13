# The mutants of S14 stage 3 (a widget's value as part of what a tick is handed, recorded and replayed, and the UI_VALUE_CHANGED event): UIInput's ValuesThisTick,
# BeginReplayedTickValues and EmitValueChangedEvents, the writer and the reader of the `uiv` segment, the two lines of RecordingSession, TickInput's equality, the
# driver's emit, and the event kind's number.
# (id, file, old, new, what it breaks, and optionally the suites that can see it). Each `old` is a text that occurs EXACTLY ONCE in its file as the run begins.
UI = 'src/core/UIInput.cpp'
IR = 'src/core/InputRecording.cpp'
RS = 'src/core/RecordingSession.cpp'
IC = 'src/core/Input.cpp'
IH = 'src/core/Input.hpp'
SD = 'src/core/SimulationDriver.cpp'
EQ = 'src/core/EventQueue.hpp'
DEFAULT_SUITES = ['test_uiinput', 'test_replay', 'test_simdriver', 'test_input']
VAL = ['test_uiinput', 'test_replay', 'test_simdriver']
CODEC = ['test_replay', 'test_simdriver']
EQS = ['test_input', 'test_replay']

M = []
def m(id, file, old, new, what, suites=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites))

# ---- ValuesThisTick
m('s3-vt-toggle-bits-inverted', UI, 'value.bits = toggle.checked ? 1u : 0u;', 'value.bits = toggle.checked ? 0u : 1u;', 'a checked toggle is recorded unchecked', VAL)
m('s3-vt-toggle-changed-pending', UI, 'value.changed = toggle.changedThisTick;', 'value.changed = toggle.changedPending;', 'a toggle\'s edge is the frame\'s latch and not the tick\'s', VAL)
m('s3-vt-toggle-changed-dropped', UI, 'value.changed = toggle.changedThisTick;', 'value.changed = false;', 'a toggle\'s edge is never recorded', VAL)
m('s3-vt-slider-changed-pending', UI, 'value.changed = slider.changedThisTick;', 'value.changed = slider.changedPending;', 'a slider\'s edge is the frame\'s latch and not the tick\'s', VAL)
m('s3-vt-slider-changed-dropped', UI, 'value.changed = slider.changedThisTick;', 'value.changed = false;', 'a slider\'s edge is never recorded', VAL)
m('s3-vt-slider-bits-truncated', UI, 'std::memcpy(&value.bits, &slider.value, sizeof(value.bits));', 'value.bits = static_cast<uint32_t>(slider.value * 1000.0f);', 'a slider\'s value is recorded to the thousandth, not as its bits', VAL)
m('s3-vt-slider-flag-false', UI, 'value.slider = true;', 'value.slider = false;', 'a slider is recorded as a toggle', VAL)
m('s3-vt-toggle-flag-true', UI, 'value.slider = false;', 'value.slider = true;', 'a toggle is recorded as a slider', VAL)
m('s3-vt-sort-removed-toggles', UI, '    std::sort(toggles.begin(), toggles.end(), byKey);\n', '', 'the toggles keep EnTT\'s order, which two runs do not share', VAL)
m('s3-vt-sort-removed-sliders', UI, '    std::sort(sliders.begin(), sliders.end(), byKey);\n', '', 'the sliders keep EnTT\'s order, which two runs do not share', VAL)
m('s3-vt-sort-descending', UI, 'return a.key < b.key; };\n    std::sort(toggles', 'return a.key > b.key; };\n    std::sort(toggles', 'the canonical order runs the other way', VAL)
m('s3-vt-sliders-first', UI, '    toggles.insert(toggles.end(), sliders.begin(), sliders.end());\n    return toggles;', '    sliders.insert(sliders.end(), toggles.begin(), toggles.end());\n    return sliders;', 'sliders before toggles', VAL)
m('s3-vt-toggle-key-constant', UI, 'value.key = ClickKeyOf(registry, entity);\n        value.bits = toggle.checked', 'value.key = 1;\n        value.bits = toggle.checked', 'every toggle has one key', VAL)
m('s3-vt-slider-key-constant', UI, 'value.key = ClickKeyOf(registry, entity);\n        std::memcpy(&value.bits', 'value.key = 1;\n        std::memcpy(&value.bits', 'every slider has one key', VAL)
m('s3-vt-skips-disabled-toggle', UI, '    for (auto [entity, toggle] : registry.view<const UIToggleComponent>().each()) {\n        Input::UiValue value;', '    for (auto [entity, toggle] : registry.view<const UIToggleComponent>().each()) {\n        if (!toggle.enabled) continue;\n        Input::UiValue value;', 'a disabled toggle is not recorded', VAL)

# ---- BeginReplayedTickValues
m('s3-rv-toggle-edge-not-cleared', UI, '        toggle.changedThisTick = false;\n        toggle.changedPending = false;\n        for (const Input::UiValue& value : values) {', '        for (const Input::UiValue& value : values) {', 'a toggle the file does not name keeps the change the live frame gave it', VAL)
m('s3-rv-toggle-pending-kept', UI, '        toggle.changedPending = false;\n        for (const Input::UiValue& value : values) {\n            if (value.slider ||', '        for (const Input::UiValue& value : values) {\n            if (value.slider ||', 'a click a watcher made reaches the tick after the replayed one (toggle)', VAL)
m('s3-rv-slider-edge-not-cleared', UI, '        slider.changedThisTick = false;\n        slider.changedPending = false;\n        for (const Input::UiValue& value : values) {', '        for (const Input::UiValue& value : values) {', 'a slider the file does not name keeps the change the live frame gave it', VAL)
m('s3-rv-slider-pending-kept', UI, '        slider.changedPending = false;\n        for (const Input::UiValue& value : values) {\n            if (!value.slider ||', '        for (const Input::UiValue& value : values) {\n            if (!value.slider ||', 'a drag a watcher made reaches the tick after the replayed one (slider)', VAL)
m('s3-rv-toggle-kind-ignored', UI, 'if (value.slider || value.key != key) continue;', 'if (value.key != key) continue;', 'a slider\'s entry sets the toggle of the same entity', VAL)
m('s3-rv-slider-kind-ignored', UI, 'if (!value.slider || value.key != key) continue;', 'if (value.key != key) continue;', 'a toggle\'s entry sets the slider of the same entity', VAL)
m('s3-rv-toggle-key-ignored', UI, 'if (value.slider || value.key != key) continue;', 'if (value.slider) continue;', 'the first listed toggle value is every toggle\'s', VAL)
m('s3-rv-slider-key-ignored', UI, 'if (!value.slider || value.key != key) continue;', 'if (!value.slider) continue;', 'the first listed slider value is every slider\'s', VAL)
m('s3-rv-toggle-eq-one', UI, 'toggle.checked = value.bits != 0u;', 'toggle.checked = value.bits == 1u;', 'a level that is not 0 or 1 is unchecked', VAL)
m('s3-rv-toggle-edge-always', UI, 'toggle.changedThisTick = value.changed;', 'toggle.changedThisTick = true;', 'every listed toggle hears a change', VAL)
m('s3-rv-slider-edge-always', UI, 'slider.changedThisTick = value.changed;', 'slider.changedThisTick = true;', 'every listed slider hears a change', VAL)
m('s3-rv-toggle-edge-never', UI, 'toggle.changedThisTick = value.changed;', 'toggle.changedThisTick = false;', 'a replayed toggle never hears a change', VAL)
m('s3-rv-slider-edge-never', UI, 'slider.changedThisTick = value.changed;', 'slider.changedThisTick = false;', 'a replayed slider never hears a change', VAL)
m('s3-rv-slider-clamped', UI, '            std::memcpy(&slider.value, &value.bits, sizeof(slider.value));\n', '            std::memcpy(&slider.value, &value.bits, sizeof(slider.value));\n            slider.value = std::clamp(slider.value, slider.minValue, slider.maxValue);\n', 'a replayed slider value is clamped to this scene\'s range', VAL)
m('s3-rv-slider-snapped', UI, '            std::memcpy(&slider.value, &value.bits, sizeof(slider.value));\n', '            std::memcpy(&slider.value, &value.bits, sizeof(slider.value));\n            slider.value = UICanvas::SnapSliderValue(UICanvas::UISliderRange{slider.minValue, slider.maxValue, slider.step, slider.horizontal}, slider.value);\n', 'a replayed slider value is snapped to this scene\'s step', VAL)
m('s3-rv-toggle-no-break', UI, '            toggle.changedThisTick = value.changed;\n            break;', '            toggle.changedThisTick = value.changed;', 'a later entry of the same name wins (equivalent: the reader refuses a name twice in a tick)', VAL)

# ---- EmitValueChangedEvents
m('s3-em-toggle-value-inverted', UI, 'event.value[0] = toggle.checked ? 1.0f : 0.0f;', 'event.value[0] = toggle.checked ? 0.0f : 1.0f;', 'the event says the opposite of the new state', VAL)
m('s3-em-toggle-kind-flag', UI, 'event.value[1] = 0.0f;', 'event.value[1] = 1.0f;', 'a toggle\'s event says it is a slider', VAL)
m('s3-em-slider-kind-flag', UI, 'event.value[1] = 1.0f;', 'event.value[1] = 0.0f;', 'a slider\'s event says it is a toggle', VAL)
m('s3-em-toggle-source-zero', UI, '        event.source = EntityIds::Of(registry, entity);\n        event.value[0] = toggle.checked ? 1.0f : 0.0f;', '        event.value[0] = toggle.checked ? 1.0f : 0.0f;', 'a toggle\'s event names nobody', VAL)
m('s3-em-slider-source-zero', UI, '        event.source = EntityIds::Of(registry, entity);\n        event.value[0] = slider.value;', '        event.value[0] = slider.value;', 'a slider\'s event names nobody', VAL)
m('s3-em-toggle-never', UI, '        if (!toggle.changedThisTick) continue;\n        EventQueue::Event event;', '        continue;\n        EventQueue::Event event;', 'a toggle\'s change is never an event', VAL)
m('s3-em-slider-never', UI, '        if (!slider.changedThisTick) continue;\n        EventQueue::Event event;', '        continue;\n        EventQueue::Event event;', 'a slider\'s change is never an event', VAL)
m('s3-em-toggle-always', UI, '        if (!toggle.changedThisTick) continue;\n        EventQueue::Event event;', '        EventQueue::Event event;', 'every toggle emits every tick', VAL)
m('s3-em-slider-always', UI, '        if (!slider.changedThisTick) continue;\n        EventQueue::Event event;', '        EventQueue::Event event;', 'every slider emits every tick', VAL)
m('s3-em-toggle-kind-user', UI, 'event.kind = EventQueue::kUiValueChanged;\n        event.source = EntityIds::Of(registry, entity);\n        event.value[0] = toggle.checked', 'event.kind = EventQueue::kUser;\n        event.source = EntityIds::Of(registry, entity);\n        event.value[0] = toggle.checked', 'a toggle\'s event is a user event', VAL)
m('s3-em-slider-kind-user', UI, 'event.kind = EventQueue::kUiValueChanged;\n        event.source = EntityIds::Of(registry, entity);\n        event.value[0] = slider.value', 'event.kind = EventQueue::kUser;\n        event.source = EntityIds::Of(registry, entity);\n        event.value[0] = slider.value', 'a slider\'s event is a user event', VAL)
m('s3-em-slider-value-zero', UI, 'event.value[0] = slider.value;', 'event.value[0] = 0.0f;', 'a slider\'s event carries no value', VAL)
m('s3-em-toggle-not-emitted', UI, '        event.value[1] = 0.0f;\n        EventQueue::Emit(registry, event);', '        event.value[1] = 0.0f;', 'a toggle\'s event is built and dropped', VAL)
m('s3-em-slider-not-emitted', UI, '        event.value[1] = 1.0f;\n        EventQueue::Emit(registry, event);', '        event.value[1] = 1.0f;', 'a slider\'s event is built and dropped', VAL)

# ---- RecordingSession, TickInput's equality
m('s3-rs-capture-dropped', RS, '        captured.uiValues = UIInput::ValuesThisTick(registry);\n', '', 'a recording holds no widget value', VAL)
m('s3-rs-install-dropped', RS, '        UIInput::BeginReplayedTickValues(registry, recorded.uiValues);\n', '', 'a replay hands the tick the watcher\'s widgets', VAL)
m('s3-eq-ignores-values', IC, 'scroll == other.scroll && uiValues == other.uiValues;', 'scroll == other.scroll;', 'two ticks that differ in a widget\'s value are equal', EQS)
m('s3-uv-eq-ignores-changed', IH, 'return key == other.key && bits == other.bits && changed == other.changed && slider == other.slider;', 'return key == other.key && bits == other.bits && slider == other.slider;', 'two widget values that differ in the edge are equal', EQS)
m('s3-uv-eq-ignores-slider', IH, 'return key == other.key && bits == other.bits && changed == other.changed && slider == other.slider;', 'return key == other.key && bits == other.bits && changed == other.changed;', 'a toggle and a slider are equal', EQS)
m('s3-uv-eq-ignores-bits', IH, 'return key == other.key && bits == other.bits && changed == other.changed && slider == other.slider;', 'return key == other.key && changed == other.changed && slider == other.slider;', 'two widget values that differ in the level are equal', EQS)
m('s3-uv-eq-ignores-key', IH, 'return key == other.key && bits == other.bits && changed == other.changed && slider == other.slider;', 'return bits == other.bits && changed == other.changed && slider == other.slider;', 'two values of different widgets are equal', EQS)

# ---- the writer of the `uiv` segment
m('s3-w-version-not-bumped', IR, '        if (!tick.uiValues.empty()) needed = std::max(needed, 3);\n', '', 'a recording with widget values says it is version 2', CODEC)
m('s3-w-edge-dropped-when-level-same', IR, 'if (seen != previousWidgets.end() && seen->second == state.first && !state.second) continue;', 'if (seen != previousWidgets.end() && seen->second == state.first) continue;', 'a change that left the level where it was is not written', CODEC)
m('s3-w-edge-never-written', IR, '(state.second ? "*" : "")', '""', 'no edge is ever written', CODEC)
m('s3-w-always-rewritten', IR, 'if (seen != previousWidgets.end() && seen->second == state.first && !state.second) continue;', 'if (seen != previousWidgets.end() && false) continue;', 'every level is written on every tick', CODEC)
m('s3-w-previous-not-updated', IR, '                previousWidgets[name] = state.first;\n', '', 'the writer forgets what it wrote (an unchanged level is written again)', CODEC)
m('s3-w-tombstone-never', IR, '                entries[it->first] = widgetEntryPrefix(it->first) + "-";\n                it = previousWidgets.erase(it);', '                it = previousWidgets.erase(it);', 'a widget that went away is never written as gone', CODEC)
m('s3-w-tombstone-not-erased', IR, '                it = previousWidgets.erase(it);', '                ++it;', 'a widget that went away is written as gone on every tick after', CODEC)
m('s3-w-kind-letter-swapped', IR, 'std::string(name.first == 0 ? "t" : "s")', 'std::string(name.first == 0 ? "s" : "t")', 'toggles are written as sliders', CODEC)
m('s3-w-hex-width', IR, 'hex(state.first, 8)', 'hex(state.first, 4)', 'a level is written in four digits', CODEC)
m('s3-w-kind-collision', IR, 'now[WidgetName{value.slider ? 1 : 0, value.key}]', 'now[WidgetName{0, value.key}]', 'a toggle and a slider on one entity are one widget', CODEC)
m('s3-w-keyword', IR, 'line << " uiv ";', 'line << " ui ";', 'the segment has another name', CODEC)
m('s3-w-comma-missing', IR, '                    if (!firstEntry) line << \',\';\n', '', 'the entries are not separated', CODEC)

# ---- the reader
m('s3-r-version-gate-removed', IR, '                    if (fileVersion < 3) {\n                        return fail(lineNumber, "a \'uiv\' segment', '                    if (false) {\n                        return fail(lineNumber, "a \'uiv\' segment', 'a version 2 file may hold a widget segment', CODEC)
m('s3-r-second-segment-allowed', IR, '                    if (sawWidgets) return fail(lineNumber, "a second \'uiv\' segment on one tick line");\n', '', 'a tick line may hold two widget segments', CODEC)
m('s3-r-duplicate-allowed', IR, '                        if (!named.insert(name).second) {', '                        if (false && !named.insert(name).second) {', 'a widget may be named twice in one tick', CODEC)
m('s3-r-toggle-level-unchecked', IR, '                        if (kind == 0 && bits > 1) {', '                        if (false) {', 'a toggle\'s level may be 7', CODEC)
m('s3-r-key-unchecked', IR, '!parseIndex(who.substr(1), key) ||\n                            !(isIndexKey(key) || (key != 0 && key <= EntityIds::kMax))', '!parseIndex(who.substr(1), key)', 'a key may be any number', CODEC)
m('s3-r-key-zero-ok', IR, '(key != 0 && key <= EntityIds::kMax)', '(key <= EntityIds::kMax)', 'the key 0 names a widget', CODEC)
m('s3-r-key-over-max-ok', IR, '(key != 0 && key <= EntityIds::kMax)', '(key != 0)', 'a key beyond the largest entity id names a widget', CODEC)
m('s3-r-tombstone-unknown-ok', IR, 'if (currentWidgets.erase(name) == 0) {', 'if (currentWidgets.erase(name) == 0 && false) {', 'a widget that never had a value can be taken away', CODEC)
m('s3-r-tombstone-keeps-level', IR, 'if (currentWidgets.erase(name) == 0) {', 'if (currentWidgets.find(name) == currentWidgets.end()) {', 'a widget taken away keeps its carried level', CODEC)
m('s3-r-tombstone-edge-ok', IR, '                            if (what == "-*") return fail(lineNumber, "\'" + piece + "\': a widget that is gone has no edge");\n', '', 'a widget that is gone may have an edge', CODEC)
m('s3-r-edge-never-read', IR, '                        if (edge) entry.widgetEdges.insert(name);\n', '', 'the edge is read and forgotten', CODEC)
m('s3-r-levels-not-recorded', IR, '            entry.widgets = currentWidgets;\n', '', 'the levels of a tick line are lost', CODEC)
m('s3-r-levels-not-carried', IR, '        for (const auto& [name, bits] : widgets) {\n            Input::UiValue value;', '        for (const auto& [name, bits] : (line != nullptr ? widgets : std::map<WidgetName, uint32_t>{})) {\n            Input::UiValue value;', 'a tick with no line has no widget values', CODEC)
m('s3-r-edge-always', IR, 'value.changed = line != nullptr && line->widgetEdges.count(name) != 0;', 'value.changed = true;', 'every widget of every tick changed', CODEC)
m('s3-r-edge-carried', IR, 'value.changed = line != nullptr && line->widgetEdges.count(name) != 0;', 'value.changed = line == nullptr ? false : (line->widgetEdges.count(name) != 0 || value.bits != 0u);', 'a widget at a non-zero level reads as changed on its own line', CODEC)
m('s3-r-kind-letter-swapped', IR, 'const int kind = who[0] == \'s\' ? 1 : 0;', 'const int kind = who[0] == \'s\' ? 0 : 1;', 'sliders are read as toggles', CODEC)
m('s3-r-kind-letter-unchecked', IR, '                        if (who[0] != \'t\' && who[0] != \'s\') {', '                        if (false) {', 'any letter names a toggle', CODEC)
m('s3-r-star-unread', IR, '                        if (what.back() == \'*\') {\n                            edge = true;', '                        if (false) {\n                            edge = true;', 'a star is not an edge', CODEC)
m('s3-r-hex-width-16', IR, 'if (!parseHex(what, 8, bits)) {', 'if (!parseHex(what, 16, bits)) {', 'a level is read in sixteen digits', CODEC)
m('s3-r-empty-level-ok', IR, 'if (equals == std::string::npos || equals == 0 || equals + 1 == piece.size()) {', 'if (equals == std::string::npos || equals == 0) {', 'a piece with no level after the equals is read', CODEC)

# ---- the tick's emit, and the number
m('s3-sd-emit-dropped', SD, '            UIInput::EmitValueChangedEvents(m_p.registry);\n', '', 'the layers step does not emit the widgets\' events', ['test_simdriver', 'test_uiinput'])
m('s3-sd-emit-after-layers', SD, '            UIInput::EmitValueChangedEvents(m_p.registry);\n            m_p.layers.FixedUpdate(m_p.registry, gameTick);\n', '            m_p.layers.FixedUpdate(m_p.registry, gameTick);\n            UIInput::EmitValueChangedEvents(m_p.registry);\n', 'the events are emitted after the layers have run (a layer\'s own emit order moves)', ['test_simdriver'])
m('s3-eq-kind-number', EQ, 'kUiValueChanged = 3,', 'kUiValueChanged = 4,', 'the event kind has another number (stage 5 pins the number: until then nothing says what it is)', VAL)
