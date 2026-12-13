# The mutants of the S14 review pass (13 December 2026): the emission order of UI_VALUE_CHANGED, the budget of widget levels in InputRecording::Parse, PlayMode's give-back of the
# navigation and scale settings, the held slider drag that reads the pointer only when it moved, the six hot-reload watches of a skin, a toggle and a slider (held by a source-text
# case), and the replayed read of a level (a script reads the recorded value on every tick, edge or not).
# (id, file, old, new, what it breaks, and optionally the suites that can see it). Each `old` is a text that occurs EXACTLY ONCE in its file as the run begins.
UI = 'src/core/UIInput.cpp'
IR = 'src/core/InputRecording.cpp'
IH = 'src/core/InputRecording.hpp'
PM = 'src/core/PlayMode.cpp'
UC = 'src/core/UICanvas.cpp'
SA = 'src/core/SupersonicApp.cpp'
DEFAULT_SUITES = ['test_uiinput', 'test_uicanvas', 'test_replay', 'test_scriptabi', 'test_simdriver', 'test_serialize', 'test_uinav']

M = []
def m(id, file, old, new, what, suites=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites))

# ---- EmitValueChangedEvents: the canonical order (F1)
SORT = '''    std::sort(changed.begin(), changed.end(), [](const Changed& a, const Changed& b) {
        if (a.slider != b.slider) return !a.slider;
        return a.key < b.key;
    });
'''
m('s6-ev-no-sort', UI, SORT, '', 'the events are emitted in the order EnTT holds the components: what a full queue keeps depends on how the world was built', ['test_uiinput'])
m('s6-ev-sliders-first', UI, 'if (a.slider != b.slider) return !a.slider;', 'if (a.slider != b.slider) return a.slider;', 'sliders before toggles', ['test_uiinput'])
m('s6-ev-key-descending', UI, 'if (a.slider != b.slider) return !a.slider;\n        return a.key < b.key;', 'if (a.slider != b.slider) return !a.slider;\n        return a.key > b.key;', 'the highest keys first, so a full queue keeps the highest', ['test_uiinput'])
m('s6-ev-kind-ignored', UI, '        if (a.slider != b.slider) return !a.slider;\n', '', 'toggles and sliders interleaved by key', ['test_uiinput'])
m('s6-ev-slider-flag-false', UI, 'Changed one{true, ClickKeyOf(registry, entity), {}};', 'Changed one{false, ClickKeyOf(registry, entity), {}};', 'a slider sorts as a toggle', ['test_uiinput'])
m('s6-ev-toggle-flag-true', UI, 'Changed one{false, ClickKeyOf(registry, entity), {}};', 'Changed one{true, ClickKeyOf(registry, entity), {}};', 'a toggle sorts as a slider', ['test_uiinput'])
m('s6-ev-emit-reversed', UI, 'for (const Changed& one : changed) EventQueue::Emit(registry, one.event);', 'for (auto it = changed.rbegin(); it != changed.rend(); ++it) EventQueue::Emit(registry, it->event);', 'the order is reversed after the sort', ['test_uiinput'])
m('s6-ev-slider-key-is-index', UI, 'Changed one{true, ClickKeyOf(registry, entity), {}};', 'Changed one{true, static_cast<uint64_t>(entt::to_entity(entity)), {}};', 'a slider is ordered by its registry index and not by its key', ['test_uiinput'])
m('s6-ev-toggle-key-is-index', UI, 'Changed one{false, ClickKeyOf(registry, entity), {}};', 'Changed one{false, static_cast<uint64_t>(entt::to_entity(entity)), {}};', 'a toggle is ordered by its registry index and not by its key', ['test_uiinput'])
m('s6-ev-toggle-unchanged-emitted', UI, '        if (!toggle.changedThisTick) continue;\n        Changed one{false', '        Changed one{false', 'every toggle is emitted, changed or not', ['test_uiinput'])

# ---- The press fold lasts the rest of the frame's ticks (F23)
m('s6-fold-restored-after-first-tick', UI,
  '        owner->pressPending = false;\n        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;\n    }\n}',
  '        owner->pressPending = false;\n        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;\n    } else if (owner != nullptr) {\n        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = true;\n    }\n}',
  'the second tick of the frame reads the pointer as the game\'s again (the bit is put back by any tick that has nothing pending)', ['test_uiinput'])
m('s6-fold-latch-kept', UI, '        owner->pressPending = false;\n        if (auto* viewport', '        if (auto* viewport', 'the latch is not spent: every tick folds until something clears it', ['test_uiinput'])

# ---- The replayed read of a level: every tick, edge or not (F24)
m('s6-rv-toggle-edge-only', UI, 'toggle.checked = value.bits != 0u;', 'if (value.changed) toggle.checked = value.bits != 0u;', 'a replayed toggle takes the file\'s level only on the tick that has an edge', ['test_scriptabi', 'test_uiinput'])
m('s6-rv-slider-edge-only', UI, 'std::memcpy(&slider.value, &value.bits, sizeof(slider.value));', 'if (value.changed) std::memcpy(&slider.value, &value.bits, sizeof(slider.value));', 'a replayed slider takes the file\'s level only on the tick that has an edge', ['test_scriptabi', 'test_uiinput'])

# ---- Parse: the budget of widget levels (F5)
m('s6-ir-budget-ge', IR, 'if (widgetLevels > maxWidgetLevels) {', 'if (widgetLevels >= maxWidgetLevels) {', 'a file of exactly the budget is refused', ['test_replay'])
m('s6-ir-budget-gt-plus', IR, 'if (widgetLevels > maxWidgetLevels) {', 'if (widgetLevels > maxWidgetLevels + 1) {', 'a file one level over the budget is read', ['test_replay'])
m('s6-ir-arg-ignored', IR, 'if (widgetLevels > maxWidgetLevels) {', 'if (widgetLevels > InputRecording::kMaxWidgetLevels) {', 'the caller\'s budget is ignored', ['test_replay'])
m('s6-ir-sum-assigned', IR, 'widgetLevels += pending[i].widgetCount * (until - pending[i].index);', 'widgetLevels = pending[i].widgetCount * (until - pending[i].index);', 'only the last line\'s levels are counted', ['test_replay'])
m('s6-ir-span-one', IR, 'widgetLevels += pending[i].widgetCount * (until - pending[i].index);', 'widgetLevels += pending[i].widgetCount * (until > pending[i].index ? 1 : 0);', 'a line\'s levels are counted for one tick and not the ticks it carries into', ['test_replay'])
m('s6-ir-span-from-zero', IR, 'widgetLevels += pending[i].widgetCount * (until - pending[i].index);', 'widgetLevels += pending[i].widgetCount * until;', 'a line\'s levels are counted from tick 0 and not from the line', ['test_replay'])
m('s6-ir-last-line-one-tick', IR, 'const uint64_t until = i + 1 < pending.size() ? pending[i + 1].index : declaredTicks;', 'const uint64_t until = i + 1 < pending.size() ? pending[i + 1].index : pending[i].index + 1;', 'the last line is carried to one tick and not to the end of the file', ['test_replay'])
m('s6-ir-next-line-ignored', IR, 'const uint64_t until = i + 1 < pending.size() ? pending[i + 1].index : declaredTicks;', 'const uint64_t until = declaredTicks;', 'every line is counted to the end of the file, so a later line\'s widgets are counted twice', ['test_replay'])
m('s6-ir-count-zero', IR, 'entry.widgetCount = currentWidgets.size();', 'entry.widgetCount = 0;', 'a line carries no widget: the budget never trips', ['test_replay'])
m('s6-ir-count-written-only', IR, 'entry.widgetCount = currentWidgets.size();', 'entry.widgetCount = entry.widgetWrites.size();', 'a line counts what it wrote and not what stands after it', ['test_replay'])
m('s6-ir-tombstone-not-kept', IR, '                            entry.widgetWrites.push_back({name, true, 0u});\n', '', 'a widget taken away is carried on into the ticks after', ['test_replay'])
m('s6-ir-write-not-kept', IR, '                        entry.widgetWrites.push_back({name, false, static_cast<uint32_t>(bits)});\n', '', 'a level written on a line is never installed', ['test_replay'])
m('s6-ir-write-bits-zero', IR, 'entry.widgetWrites.push_back({name, false, static_cast<uint32_t>(bits)});', 'entry.widgetWrites.push_back({name, false, 0u});', 'a level is installed as zero', ['test_replay'])
m('s6-ir-gone-as-write', IR, '                if (write.gone) widgets.erase(write.name);\n                else widgets[write.name] = write.bits;', '                widgets[write.name] = write.bits;', 'a tombstone writes a zero level and the widget stays', ['test_replay'])
m('s6-ir-write-as-gone', IR, '                if (write.gone) widgets.erase(write.name);', '                if (true) widgets.erase(write.name);', 'every write is a tombstone', ['test_replay'])
m('s6-ir-writes-not-applied', IR, '            for (const PendingTick::WidgetWrite& write : line->widgetWrites) {\n                if (write.gone) widgets.erase(write.name);\n                else widgets[write.name] = write.bits;\n            }\n', '', 'the writes of a line are never applied to the carried map', ['test_replay'])
m('s6-ir-map-copy-per-line', IR, '            entry.widgetCount = currentWidgets.size();\n', '            entry.widgetCount = currentWidgets.size();\n            { static std::vector<std::map<WidgetName, uint32_t>> hoard; hoard.push_back(currentWidgets); }\n', 'every tick line keeps a copy of the whole map of carried levels (the reading before the review pass), so a hostile file holds a gigabyte before the budget is looked at', ['test_replay'])
m('s6-ih-budget-small', IH, 'static constexpr uint64_t kMaxWidgetLevels = uint64_t{1} << 26;', 'static constexpr uint64_t kMaxWidgetLevels = uint64_t{1} << 20;', 'the default budget is sixty-four times smaller', ['test_replay'])
m('s6-ih-budget-huge', IH, 'static constexpr uint64_t kMaxWidgetLevels = uint64_t{1} << 26;', 'static constexpr uint64_t kMaxWidgetLevels = uint64_t{1} << 40;', 'the default budget is sixteen thousand times larger', ['test_replay'])

# ---- PlayMode: Stop gives back the navigation and the scale (F6)
m('s6-pm-nav-not-saved', PM, 'm_navigationBefore = navigation != nullptr ? std::optional<UICanvas::UINavigationSettings>(*navigation) : std::nullopt;', '(void)navigation; m_navigationBefore = std::nullopt;', 'Play forgets the navigation settings it found', ['test_scriptabi'])
m('s6-pm-scale-not-saved', PM, 'm_scaleBefore = scale != nullptr ? std::optional<UICanvas::UIScaleSettings>(*scale) : std::nullopt;', '(void)scale; m_scaleBefore = std::nullopt;', 'Play forgets the scale settings it found', ['test_scriptabi'])
m('s6-pm-nav-not-restored', PM, '    if (m_navigationBefore) registry.ctx().insert_or_assign(*m_navigationBefore);\n    else registry.ctx().erase<UICanvas::UINavigationSettings>();\n', '', 'Stop leaves the navigation a script set', ['test_scriptabi'])
m('s6-pm-scale-not-restored', PM, '    if (m_scaleBefore) registry.ctx().insert_or_assign(*m_scaleBefore);\n    else registry.ctx().erase<UICanvas::UIScaleSettings>();\n', '', 'Stop leaves the scale a script set', ['test_scriptabi'])
m('s6-pm-nav-absent-kept', PM, '    else registry.ctx().erase<UICanvas::UINavigationSettings>();\n', '', 'a game that had no navigation settings keeps the ones a script made', ['test_scriptabi'])
m('s6-pm-scale-absent-kept', PM, '    else registry.ctx().erase<UICanvas::UIScaleSettings>();\n', '', 'a game that had no scale settings keeps the ones a script made', ['test_scriptabi'])
m('s6-pm-nav-swapped-for-scale', PM, 'if (m_navigationBefore) registry.ctx().insert_or_assign(*m_navigationBefore);', 'if (m_navigationBefore) registry.ctx().insert_or_assign(UICanvas::UINavigationSettings{});', 'Stop gives back the defaults and not what the game had', ['test_scriptabi'])
m('s6-pm-scale-default-on-restore', PM, 'if (m_scaleBefore) registry.ctx().insert_or_assign(*m_scaleBefore);', 'if (m_scaleBefore) registry.ctx().insert_or_assign(UICanvas::UIScaleSettings{});', 'Stop gives back the default scale and not the game\'s reference height', ['test_scriptabi'])
m('s6-pm-nav-not-reset', PM, '    m_navigationBefore.reset();\n', '', 'a later Stop would give back a stale copy (equivalent: Stop returns early when not playing)', ['test_scriptabi'])
m('s6-pm-scale-not-reset', PM, '    m_scaleBefore.reset();\n', '', 'the same for the scale (equivalent for the same reason)', ['test_scriptabi'])
m('s6-pm-saved-after-reset-of-state', PM, '    const auto* navigation = registry.ctx().find<UICanvas::UINavigationSettings>();\n', '    const UICanvas::UINavigationSettings* navigation = nullptr;\n', 'the navigation settings are never found at Play', ['test_scriptabi'])

# ---- UpdateSlider: a held drag reads the pointer only when it moved (F3)
m('s6-uc-always-read', UC, 'readsThePointer = pointer.position != previous.lastPointer;', 'readsThePointer = true;', 'the old behaviour: a held drag reads the pointer every frame', ['test_uicanvas', 'test_uiinput'])
m('s6-uc-never-read', UC, 'readsThePointer = pointer.position != previous.lastPointer;', 'readsThePointer = false;', 'a held drag never reads the pointer again', ['test_uicanvas', 'test_uiinput', 'test_uinav'])
m('s6-uc-x-only', UC, 'readsThePointer = pointer.position != previous.lastPointer;', 'readsThePointer = pointer.position.x != previous.lastPointer.x;', 'a pointer that moved across the other axis is not read', ['test_uicanvas'])
m('s6-uc-y-only', UC, 'readsThePointer = pointer.position != previous.lastPointer;', 'readsThePointer = pointer.position.y != previous.lastPointer.y;', 'a pointer that moved along the axis only is not read (a horizontal drag is dead)', ['test_uicanvas', 'test_uiinput'])
m('s6-uc-last-not-stored', UC, '    state.lastPointer = pointer.position;\n', '', 'the state never remembers where the pointer was', ['test_uicanvas', 'test_uiinput'])
m('s6-uc-last-stored-on-read-only', UC, '    state.lastPointer = pointer.position;\n', '    state.lastPointer = (state.dragging && readsThePointer) ? pointer.position : previous.lastPointer;\n', 'the position is remembered only by a read', ['test_uicanvas', 'test_uiinput'])
m('s6-uc-press-guarded', UC, '    bool readsThePointer = true;', '    bool readsThePointer = pointer.position != previous.lastPointer;', 'a press at the place the last drag ended reads nothing', ['test_uicanvas'])
m('s6-uc-compare-previous-value', UC, 'readsThePointer = pointer.position != previous.lastPointer;', 'readsThePointer = alongOf(range, rect, pointer.position) != alongOf(range, rect, previous.lastPointer);', 'the pointer is compared along the axis in the CURRENT rectangle: a layout that moves under a still pointer reads it again... but a cross-axis move is lost', ['test_uicanvas', 'test_uiinput'])
m('s6-ui-last-not-carried-in', UI, 'slider.grabOffset, false, slider.lastPointer };', 'slider.grabOffset, false };', 'the component\'s pointer memory is not handed to the rule', ['test_uiinput'])
m('s6-ui-last-not-stored-back', UI, '        slider.lastPointer = state.lastPointer;\n', '', 'the rule\'s pointer memory is not kept on the component', ['test_uiinput'])
m('s6-ui-last-not-reset-hidden', UI, '            slider.lastPointer = glm::vec2(0.0f);\n', '', 'a hidden slider keeps its pointer memory (equivalent: only a held drag reads it and a press writes it)', ['test_uiinput'])

# ---- The six hot-reload watches of a skin, a toggle and a slider (F18)
m('s6-sa-watch-skin', SA, '                    if (!path->empty()) m_assetWatcher.Watch(*path);\n', '                    (void)path;\n', 'a button skin\'s five pictures are not watched', ['test_simdriver'])
m('s6-sa-watch-toggle-on', SA, '                if (!toggle.onImage.empty()) m_assetWatcher.Watch(toggle.onImage);\n', '', 'a toggle\'s checked picture is not watched', ['test_simdriver'])
m('s6-sa-watch-toggle-off', SA, '                if (!toggle.offImage.empty()) m_assetWatcher.Watch(toggle.offImage);\n', '', 'a toggle\'s unchecked picture is not watched', ['test_simdriver'])
m('s6-sa-watch-slider-track', SA, '                if (!slider.trackImage.empty()) m_assetWatcher.Watch(slider.trackImage);\n', '', 'a slider\'s track picture is not watched', ['test_simdriver'])
m('s6-sa-watch-slider-fill', SA, '                if (!slider.fillImage.empty()) m_assetWatcher.Watch(slider.fillImage);\n', '', 'a slider\'s fill picture is not watched', ['test_simdriver'])
m('s6-sa-watch-slider-handle', SA, '                if (!slider.handleImage.empty()) m_assetWatcher.Watch(slider.handleImage);\n', '', 'a slider\'s handle picture is not watched', ['test_simdriver'])
m('s6-sa-watch-skin-wrong-picture', SA, '&button.skin.pressed, &button.skin.disabled, &button.skin.focused}', '&button.skin.pressed, &button.skin.disabled}', 'the focused picture of a skin is not watched', ['test_simdriver'])
m('s6-sa-watch-toggle-wrong', SA, 'if (!toggle.offImage.empty()) m_assetWatcher.Watch(toggle.offImage);', 'if (!toggle.offImage.empty()) m_assetWatcher.Watch(toggle.onImage);', 'the checked picture is watched twice and the unchecked one never', ['test_simdriver'])
