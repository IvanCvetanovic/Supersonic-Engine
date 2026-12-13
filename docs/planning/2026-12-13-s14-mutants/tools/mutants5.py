# The mutants of S14 stage 5 (the script ABI's widgets block, 14.11 provisional): the eleven calls of SupersonicScriptWidgets in ScriptEngine.cpp, the six elements ui->setVisible
# learned to reach, the block's wiring in MakeBlocks and in the pass's context, the two constants of the header, and the sample plugin's SettingsMenuScript.
# (id, file, old, new, what it breaks, and optionally the suites that can see it). Each `old` is a text that occurs EXACTLY ONCE in its file as the run begins.
SE = 'src/core/ScriptEngine.cpp'
HD = 'src/core/ScriptPluginApi.h'
SP = 'plugins/sample_scripts/SampleScripts.cpp'
DEFAULT_SUITES = ['test_scriptabi', 'test_scripts', 'test_uiinput', 'test_events']
SAMPLE = ['test_scripts']

M = []
def m(id, file, old, new, what, suites=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites))

# ---- isChecked, setChecked
m('s5-ic-inverted', SE, 'return (toggle && toggle->checked) ? 1 : 0;', 'return (toggle && !toggle->checked) ? 1 : 0;', 'isChecked reads the opposite')
m('s5-ic-any-toggle', SE, 'return (toggle && toggle->checked) ? 1 : 0;', 'return toggle ? 1 : 0;', 'every toggle reads as checked')
m('s5-sc-latches', SE, 'UIInput::SetToggleChecked(*registry, entity, checked != 0, false);', 'UIInput::SetToggleChecked(*registry, entity, checked != 0, true);', 'a script is told of its own write one tick later')
m('s5-sc-inverted', SE, 'UIInput::SetToggleChecked(*registry, entity, checked != 0, false);', 'UIInput::SetToggleChecked(*registry, entity, checked == 0, false);', 'setChecked writes the opposite')
m('s5-sc-no-radio', SE, 'UIInput::SetToggleChecked(*registry, entity, checked != 0, false);', 'if (auto* toggle = registry->try_get<UIToggleComponent>(entity)) toggle->checked = checked != 0;', 'a radio group is not resolved by a script write')

# ---- getValue, setValue
m('s5-gv-fallback', SE, 'return slider ? slider->value : 0.0f;', 'return slider ? slider->value : 1.0f;', 'an element that is not a slider reads 1')
m('s5-gv-min', SE, 'return slider ? slider->value : 0.0f;', 'return slider ? slider->minValue : 0.0f;', 'getValue reads the minimum')
m('s5-sv-latches', SE, 'UIInput::SetSliderValue(*registry, entity, value, false);', 'UIInput::SetSliderValue(*registry, entity, value, true);', 'a script is told of its own slider write')
m('s5-sv-raw', SE, 'UIInput::SetSliderValue(*registry, entity, value, false);', 'if (auto* slider = registry->try_get<UISliderComponent>(entity)) slider->value = value;', 'setValue neither clamps nor snaps')

# ---- wasChanged
m('s5-wc-no-toggle', SE, 'if (const auto* toggle = registry->try_get<UIToggleComponent>(entity)) return toggle->changedThisTick ? 1 : 0;', '', 'a toggle never reports a change')
m('s5-wc-no-slider', SE, 'if (const auto* slider = registry->try_get<UISliderComponent>(entity)) return slider->changedThisTick ? 1 : 0;', '', 'a slider never reports a change')
m('s5-wc-toggle-pending', SE, 'return toggle->changedThisTick ? 1 : 0;', 'return toggle->changedPending ? 1 : 0;', 'a toggle reports the frame latch and not the tick one')
m('s5-wc-slider-pending', SE, 'return slider->changedThisTick ? 1 : 0;', 'return slider->changedPending ? 1 : 0;', 'a slider reports the frame latch and not the tick one')

# ---- setEnabled
m('s5-se-no-button', SE, 'if (auto* button = registry->try_get<UIButtonComponent>(entity)) button->enabled = on;', '', 'a button cannot be enabled or disabled')
m('s5-se-no-field', SE, 'if (auto* field = registry->try_get<UITextFieldComponent>(entity)) field->enabled = on;', '', 'a text field cannot be enabled or disabled')
m('s5-se-no-toggle', SE, 'if (auto* toggle = registry->try_get<UIToggleComponent>(entity)) toggle->enabled = on;', '', 'a toggle cannot be enabled or disabled')
m('s5-se-no-slider', SE, 'if (auto* slider = registry->try_get<UISliderComponent>(entity)) slider->enabled = on;', '', 'a slider cannot be enabled or disabled')
m('s5-se-inverted', SE, 'const bool on = enabled != 0;', 'const bool on = enabled == 0;', 'setEnabled does the opposite')

# ---- setFocus
m('s5-sf-zero-keeps', SE, 'if (auto* state = registry->ctx().find<UICanvas::UINavigationState>()) state->focused = entt::null;', 'if (registry->ctx().find<UICanvas::UINavigationState>()) {}', 'the token 0 does not take the focus away')
m('s5-sf-refuses-button', SE, 'if (!registry->all_of<UIButtonComponent>(entity) && !registry->all_of<UIToggleComponent>(entity) && !registry->all_of<UISliderComponent>(entity)) return;', 'if (!registry->all_of<UIToggleComponent>(entity) && !registry->all_of<UISliderComponent>(entity)) return;', 'a button cannot be focused by a script')
m('s5-sf-refuses-toggle', SE, 'if (!registry->all_of<UIButtonComponent>(entity) && !registry->all_of<UIToggleComponent>(entity) && !registry->all_of<UISliderComponent>(entity)) return;', 'if (!registry->all_of<UIButtonComponent>(entity) && !registry->all_of<UISliderComponent>(entity)) return;', 'a toggle cannot be focused by a script')
m('s5-sf-refuses-slider', SE, 'if (!registry->all_of<UIButtonComponent>(entity) && !registry->all_of<UIToggleComponent>(entity) && !registry->all_of<UISliderComponent>(entity)) return;', 'if (!registry->all_of<UIButtonComponent>(entity) && !registry->all_of<UIToggleComponent>(entity)) return;', 'a slider cannot be focused by a script')
m('s5-sf-accepts-anything', SE, 'if (!registry->all_of<UIButtonComponent>(entity) && !registry->all_of<UIToggleComponent>(entity) && !registry->all_of<UISliderComponent>(entity)) return;', '', 'a label or a text field can be focused')
m('s5-sf-shows-ring', SE, '    state->focused = entity;\n}', '    state->focused = entity;\n    state->ringVisible = true;\n}', 'a script that focuses draws the ring for a player on a mouse')
m('s5-sf-no-state', SE, 'if (!state) state = &registry->ctx().emplace<UICanvas::UINavigationState>();', 'if (!state) return;', 'a game that never navigated cannot be given a focus')

# ---- setNavigation
m('s5-sn-inverted', SE, 'settings->enabled = enabled != 0;', 'settings->enabled = enabled == 0;', 'setNavigation does the opposite')
m('s5-sn-no-create', SE, 'if (!settings) settings = &registry->ctx().emplace<UICanvas::UINavigationSettings>();', 'if (!settings) return;', 'a game with no settings cannot turn navigation on')
m('s5-sn-resets', SE, 'settings->enabled = enabled != 0;', '*settings = UICanvas::UINavigationSettings{};\n    settings->enabled = enabled != 0;', 'the game\'s wrap, capture and ring settings are lost')

# ---- uiScale, setUiScale
m('s5-us-absent', SE, 'if (!settings) return 1.0f;\n    return (settings->userScale', 'if (!settings) return 0.0f;\n    return (settings->userScale', 'no settings reads 0')
m('s5-us-no-finite', SE, '(settings->userScale > 0.0f && std::isfinite(settings->userScale)) ? settings->userScale : 1.0f', '(settings->userScale > 0.0f) ? settings->userScale : 1.0f', 'a stored infinity or NaN reads as it is')
m('s5-us-no-positive', SE, '(settings->userScale > 0.0f && std::isfinite(settings->userScale)) ? settings->userScale : 1.0f', 'std::isfinite(settings->userScale) ? settings->userScale : 1.0f', 'a stored zero or negative factor reads as it is')
m('s5-sus-no-refusal', SE, 'if (!std::isfinite(scale)) return;', '', 'a NaN or an infinity is written')
m('s5-sus-negative-kept', SE, 'settings->userScale = scale > 0.0f ? scale : 1.0f;', 'settings->userScale = scale;', 'a factor not above zero is stored as given')
m('s5-sus-no-create', SE, 'if (!settings) settings = &registry->ctx().emplace<UICanvas::UIScaleSettings>();', 'if (!settings) return;', 'a game with no scale settings cannot set one')
m('s5-sus-resets', SE, 'settings->userScale = scale > 0.0f ? scale : 1.0f;', '*settings = UICanvas::UIScaleSettings{};\n    settings->userScale = scale > 0.0f ? scale : 1.0f;', 'the game\'s reference size and mode are lost')

# ---- setImage
m('s5-si-appends', SE, 'if (auto* image = registry->try_get<UIImageComponent>(entity)) image->path = path;', 'if (auto* image = registry->try_get<UIImageComponent>(entity)) image->path += path;', 'the path is appended to')
m('s5-si-empty-refused', SE, 'if (entity == entt::null || !path) return;\n\n    // The file by asset path', 'if (entity == entt::null || !path || path[0] == \'\\0\') return;\n\n    // The file by asset path', 'an empty path does not clear the image')

# ---- ui->setVisible reaches the rest
m('s5-vis-no-field', SE, 'if (auto* field = registry->try_get<UITextFieldComponent>(entity)) field->visible = show;', '', 'a text field cannot be hidden by a script')
m('s5-vis-no-image', SE, 'if (auto* image = registry->try_get<UIImageComponent>(entity)) image->visible = show;', '', 'an image cannot be hidden by a script')
m('s5-vis-no-shape', SE, 'if (auto* shape = registry->try_get<UIShapeComponent>(entity)) shape->visible = show;', '', 'a shape cannot be hidden by a script')
m('s5-vis-no-stack', SE, 'if (auto* stack = registry->try_get<UIStackComponent>(entity)) stack->visible = show;', '', 'a stack cannot be hidden by a script')
m('s5-vis-no-toggle', SE, 'if (auto* toggle = registry->try_get<UIToggleComponent>(entity)) toggle->visible = show;', '', 'a toggle cannot be hidden by a script')
m('s5-vis-no-slider', SE, 'if (auto* slider = registry->try_get<UISliderComponent>(entity)) slider->visible = show;', '', 'a slider cannot be hidden by a script')

# ---- wiring
m('s5-wire-ctx', SE, '        ctx.widgets = &blocks.widgets;\n', '', 'the pass hands a script no widgets block')
m('s5-wire-opaque', SE, 'SupersonicScriptWidgets{&registry, scriptWidgetsIsChecked,', 'SupersonicScriptWidgets{nullptr, scriptWidgetsIsChecked,', 'the block has no registry to act on')
m('s5-wire-swap-read', SE, 'SupersonicScriptWidgets{&registry, scriptWidgetsIsChecked, scriptWidgetsSetChecked, scriptWidgetsGetValue, scriptWidgetsSetValue,\n                                scriptWidgetsWasChanged,',
  'SupersonicScriptWidgets{&registry, scriptWidgetsWasChanged, scriptWidgetsSetChecked, scriptWidgetsGetValue, scriptWidgetsSetValue,\n                                scriptWidgetsIsChecked,', 'isChecked and wasChanged are each other\'s')
m('s5-wire-swap-write', SE, 'scriptWidgetsSetChecked, scriptWidgetsGetValue, scriptWidgetsSetValue,\n                                scriptWidgetsWasChanged, scriptWidgetsSetEnabled,',
  'scriptWidgetsSetEnabled, scriptWidgetsGetValue, scriptWidgetsSetValue,\n                                scriptWidgetsWasChanged, scriptWidgetsSetChecked,', 'setChecked and setEnabled are each other\'s')

# ---- the header's constants
m('s5-hdr-event', HD, '#define SUPERSONIC_EVENT_UI_VALUE_CHANGED 3', '#define SUPERSONIC_EVENT_UI_VALUE_CHANGED 4', 'the event kind a plugin is told is not the engine\'s')
m('s5-hdr-minor', HD, '#define SUPERSONIC_SCRIPT_API_MINOR 11', '#define SUPERSONIC_SCRIPT_API_MINOR 10', 'the engine says it is 14.10')

# ---- the sample plugin
m('s5-sample-no-navigation', SP, 'w->setNavigation(w->opaque, 1);', '', 'the menu does not turn navigation on', SAMPLE)
m('s5-sample-no-focus', SP, 'w->setFocus(w->opaque, volume);', '', 'the menu does not focus its first widget', SAMPLE)
m('s5-sample-mute-inverted', SP, 'w->setEnabled(w->opaque, volume, isMuted ? 0 : 1);', 'w->setEnabled(w->opaque, volume, isMuted ? 1 : 0);', 'muting enables the slider and unmuting disables it', SAMPLE)
m('s5-sample-count-two', SP, 'if (heard > 0) data->setState', 'if (heard > 1) data->setState', 'a single edit is not counted', SAMPLE)
m('s5-sample-scale-unused', SP, 'w->setUiScale(w->opaque, factor);', '', 'the scale slider does not set the scale', SAMPLE)
m('s5-sample-volume-unkept', SP, '        data->setState(data->opaque, self, "volume", w->getValue(w->opaque, volume));\n        ++heard;', '        ++heard;', 'a volume edit is counted and not kept', SAMPLE)
m('s5-sample-mute-unkept', SP, '        data->setState(data->opaque, self, "muted", static_cast<float>(isMuted));', '', 'a mute edit is not kept', SAMPLE)
m('s5-sample-always-reads', SP, 'if (w->wasChanged(w->opaque, volume)) {', 'if (w->isChecked(w->opaque, muted) || true) {', 'the volume is read on every tick and not on the ticks with an edit', SAMPLE)
m('s5-sample-name', SP, '"SettingsMenuScript", &settingsMenuScript', '"SettingsMenu", &settingsMenuScript', 'the script is registered under another name', SAMPLE)
m('s5-sample-initial-volume', SP, 'data->setState(data->opaque, self, "volume", w->getValue(w->opaque, volume));\n        data->setState(data->opaque, self, "muted"', 'data->setState(data->opaque, self, "volume", 0.0f);\n        data->setState(data->opaque, self, "muted"', 'the starting volume is not read', SAMPLE)
