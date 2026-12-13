# The mutants of S14 stage 1 (who owns the pointer: UIInput::ResolvePointerOwner, PointerOwnerNeeded, UIPointerOwnership, the BeginTickClicks and DiscardPendingClicks latch,
# UISystem::ResolvePointerOwner, blocksGame in the codec and the components, and the two call sites): (id, file, old, new, what it breaks, and optionally the suites that can see it).
UI = 'src/core/UIInput.cpp'
US = 'src/core/UISystem.cpp'
CODEC = 'src/core/ComponentCodec.cpp'
COMP = 'src/core/Components.hpp'
APP = 'src/core/SupersonicApp.cpp'
ED = 'src/editor/EditorLayer.cpp'
DEFAULT_SUITES = ['test_uiinput', 'test_uilayer', 'test_serialize', 'test_undo']
SD = ['test_simdriver']

M = []
def m(id, file, old, new, what, suites=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites))

# ---- UIInput::ResolvePointerOwner: the rule
m('s1-release-frame-not-owned', UI, 'owner.owned = (pointer.down || wasDown) ? owner.pressedOnUI : blocks;', 'owner.owned = pointer.down ? owner.pressedOnUI : blocks;', 'the release frame is not the press\'s: a game acts on a release the UI took', ['test_uiinput'])
m('s1-owned-is-just-blocks', UI, 'owner.owned = (pointer.down || wasDown) ? owner.pressedOnUI : blocks;', 'owner.owned = blocks;', 'no press memory: a drag that began on UI is the game\'s once it leaves the element, and one that began in the world is the UI\'s over a button', ['test_uiinput'])
m('s1-press-edge-every-down-frame', UI, 'const bool pressEdge = pointer.down && !wasDown;', 'const bool pressEdge = pointer.down;', 'every held frame is a press: a drag from empty space across a button becomes the UI\'s', ['test_uiinput'])
m('s1-press-edge-from-callers-wasdown', UI, 'const bool pressEdge = pointer.down && !wasDown;', 'const bool pressEdge = pointer.down && !pointer.wasDown;', 'the caller\'s wasDown (which a replay, a pause and a skipped frame get wrong) decides the edge', ['test_uiinput'])
m('s1-pressed-never-cleared', UI, '    } else if (!pointer.down && !wasDown) {\n        owner.pressedOnUI = false;\n    }', '    }', 'a press that began on UI is remembered for ever (the pointer is "owned" over empty space)', ['test_uiinput'])
m('s1-pressed-on-anything-topmost', UI, 'owner.pressedOnUI = blocks;', 'owner.pressedOnUI = topmost.any;', 'a press on a decorative panel is remembered as the UI\'s', ['test_uiinput'])
m('s1-anything-topmost-blocks', UI, 'const bool blocks = topmost.any && topmost.blocksGame;', 'const bool blocks = topmost.any;', 'blocksGame is not read: a decorative panel eats the game\'s tap', ['test_uiinput'])
m('s1-nothing-blocks', UI, 'const bool blocks = topmost.any && topmost.blocksGame;', 'const bool blocks = false;', 'no element ever blocks (the whole pass does nothing)', ['test_uiinput'])
m('s1-button-blocksgame-ignored', UI, 'entity, button.blocksGame);', 'entity, true);', 'a button that lets the game through blocks anyway', ['test_uiinput'])
m('s1-field-blocksgame-ignored', UI, 'entity, field.blocksGame);', 'entity, true);', 'a field that lets the game through blocks anyway', ['test_uiinput'])
m('s1-panel-blocksgame-ignored', UI, 'entity, panel.blocksGame);', 'entity, true);', 'a decorative panel blocks anyway', ['test_uiinput'])
m('s1-panel-blocksgame-inverted', UI, 'entity, panel.blocksGame);', 'entity, !panel.blocksGame);', 'a panel blocks exactly when it says it does not', ['test_uiinput'])
m('s1-fold-raises', UI, '    if (owner.owned) {\n        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;', '    if (!owner.owned) {\n        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;', 'the fold is lowered while the game owns the pointer instead of while the UI does', ['test_uiinput'])
m('s1-fold-never', UI, '    if (owner.owned) {\n        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;', '    if (owner.owned && false) {\n        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;', 'the answer is never folded into ViewportInfo', ['test_uiinput'])
m('s1-fold-creates-a-viewport', UI, '        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;\n    }\n}\n\nconst UIPointerOwnership& PointerOwner', '        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{gameRect, false});\n    }\n}\n\nconst UIPointerOwnership& PointerOwner', 'a registry with no ViewportInfo gets one (and a game with none starts seeing one)', ['test_uiinput'])
m('s1-lastdown-from-callers-wasdown', UI, 'owner.lastDown = pointer.down;', 'owner.lastDown = pointer.wasDown;', 'the pass\'s own memory of the last call is the caller\'s wasDown', ['test_uiinput'])
m('s1-lastdown-never-kept', UI, 'owner.lastDown = pointer.down;', '', 'the pass never remembers the pointer was down: every held frame is a press edge', ['test_uiinput'])
m('s1-early-out-missing', UI, '    if (!PointerOwnerNeeded(registry)) {\n        owner.pressedOnUI = false;\n        owner.pressPending = false;\n        return;\n    }', '', 'a scene with nothing interactive runs the whole pass', ['test_uiinput'])
m('s1-early-out-keeps-pressed', UI, '    if (!PointerOwnerNeeded(registry)) {\n        owner.pressedOnUI = false;', '    if (!PointerOwnerNeeded(registry)) {', 'the early out leaves a press the last scene had on its books', ['test_uiinput'])
m('s1-early-out-keeps-pending', UI, '        owner.pressedOnUI = false;\n        owner.pressPending = false;\n        return;', '        owner.pressedOnUI = false;\n        return;', 'the early out leaves a pending press behind to fold the first tick of the next scene', ['test_uiinput'])
m('s1-needed-ignores-buttons', UI, '    if (registry.view<const UIButtonComponent>().size() != 0) return true;\n', '', 'a scene of buttons is thought to need no pass', ['test_uiinput'])
m('s1-needed-ignores-fields', UI, '    if (registry.view<const UITextFieldComponent>().size() != 0) return true;\n', '', 'a scene of fields is thought to need no pass', ['test_uiinput'])
m('s1-needed-ignores-blocking-panels', UI, '        if (panel.blocksGame) return true;', '        if (panel.blocksGame && false) return true;', 'a lid panel alone is thought to need no pass', ['test_uiinput'])
m('s1-needed-any-panel', UI, '        if (panel.blocksGame) return true;', '        if (panel.blocksGame || true) return true;', 'any panel at all makes a scene need the pass (a HUD of bars pays for a layout)', ['test_uiinput'])
m('s1-pending-always-set', UI, '        if (blocks) owner.pressPending = true;', '        owner.pressPending = true;', 'a press the game owns folds the next tick too', ['test_uiinput'])
m('s1-pending-never-set', UI, '        if (blocks) owner.pressPending = true;', '', 'a tap shorter than the gap between two ticks reaches the game', ['test_uiinput'])
m('s1-begintick-no-fold', UI, '        owner->pressPending = false;\n        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;', '        owner->pressPending = false;', 'BeginTickClicks clears the latch and tells the tick nothing', ['test_uiinput'])
m('s1-begintick-keeps-pending', UI, '        owner->pressPending = false;\n        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;', '        if (auto* viewport = registry.ctx().find<ViewportInfo>(); viewport != nullptr) viewport->pointerOverGame = false;', 'the latch is never emptied: every later tick is folded too', ['test_uiinput'])
m('s1-discard-keeps-pending', UI, '    if (auto* owner = registry.ctx().find<UIPointerOwnership>()) owner->pressPending = false;', '', 'a press nothing was ticking for folds the first tick after Play', ['test_uiinput'])
m('s1-topmost-not-reported', UI, 'owner.topmost = topmost.any ? topmost.entity : entt::null;', 'owner.topmost = entt::null;', 'the element that decided is not named', ['test_uiinput'])
m('s1-pointer-inactive-still-hits', UI, '    if (!pointer.active) return topmost;\n', '', 'an inactive pointer (off the viewport, locked) is under an element', ['test_uiinput'])
m('s1-degenerate-rect-hit', UI, '    if (screenSize.x >= 1.0f && screenSize.y >= 1.0f) {\n        topmost = topmostUnderPointer(registry, gameRect, UICanvas::ScaleOf(registry, gameRect), stacked, pointer);', '    if ((screenSize.x >= 1.0f && screenSize.y >= 1.0f) || true) {\n        topmost = topmostUnderPointer(registry, gameRect, UICanvas::ScaleOf(registry, gameRect), stacked, pointer);', 'a rectangle with no area is a screen', ['test_uiinput'])
m('s1-scale-is-one', UI, 'topmost = topmostUnderPointer(registry, gameRect, UICanvas::ScaleOf(registry, gameRect), stacked, pointer);', 'topmost = topmostUnderPointer(registry, gameRect, 1.0f, stacked, pointer);', 'the ownership pass hit-tests at scale 1 whatever the settings say', ['test_uiinput'])

# ---- UISystem::ResolvePointerOwner (the half that lays out)
m('s1-wrap-viewport-flag-ignored', US, 'pointer.active = viewport != nullptr && viewport->pointerOverGame && cursorFree;', 'pointer.active = viewport != nullptr && cursorFree;', 'a pointer the window says is over something else is under the UI', ['test_uilayer'])
m('s1-wrap-cursor-ignored', US, 'pointer.active = viewport != nullptr && viewport->pointerOverGame && cursorFree;', 'pointer.active = viewport != nullptr && viewport->pointerOverGame && (cursorFree || true);', 'a locked cursor is on the UI', ['test_uilayer'])
m('s1-wrap-layout-always', US, 'size.x >= 1.0f && size.y >= 1.0f && UIInput::PointerOwnerNeeded(registry)) {', 'size.x >= 1.0f && size.y >= 1.0f) {', 'a label-only scene lays a layout out', ['test_uilayer'])
m('s1-wrap-no-layout-used', US, 'stacked = layoutStacksImpl(registry, rect, font, UICanvas::ScaleOf(registry, rect));', 'stacked = layoutStacksImpl(registry, rect, font, UICanvas::ScaleOf(registry, rect));\n        stacked = UICanvas::StackedLayout{};', 'the layout is computed and thrown away (a clipped row takes the press)', ['test_uilayer'])
m('s1-wrap-scale-is-one', US, 'stacked = layoutStacksImpl(registry, rect, font, UICanvas::ScaleOf(registry, rect));', 'stacked = layoutStacksImpl(registry, rect, font, 1.0f);', 'the layout is made at scale 1 whatever the settings say', ['test_uilayer'])
m('s1-wrap-position-dropped', US, '    pointer.position = pointerPosition;\n', '    pointer.position = pointerPosition * 0.0f;\n', 'the pointer is at the origin', ['test_uilayer'])
m('s1-wrap-down-dropped', US, '    pointer.down = pointerDown;\n', '    pointer.down = pointerDown && false;\n', 'the button is never down', ['test_uilayer'])
m('s1-wrap-no-viewport-still-laid-out', US, 'if (viewport != nullptr && size.x >= 1.0f', 'if (size.x >= 1.0f', 'with no ViewportInfo a layout is computed against an empty rectangle', ['test_uilayer'])

# ---- the codec and the defaults
m('s1-codec-button-writes-nothing', CODEC, '        if (!button->blocksGame) out << indent << "  \\"BlocksGame\\": false,\\n";', '', 'a click-through button comes back from a save as one that blocks', ['test_serialize', 'test_undo'])
m('s1-codec-field-writes-nothing', CODEC, '        if (!field->blocksGame) out << indent << "  \\"BlocksGame\\": false,\\n";', '', 'a click-through field comes back from a save as one that blocks', ['test_serialize', 'test_undo'])
m('s1-codec-panel-writes-nothing', CODEC, '        if (panel->blocksGame) out << indent << "  \\"BlocksGame\\": true,\\n";', '', 'a lid panel comes back from a save as decoration', ['test_serialize', 'test_undo'])
m('s1-codec-button-writes-always', CODEC, '        if (!button->blocksGame) out << indent << "  \\"BlocksGame\\": false,\\n";', '        out << indent << "  \\"BlocksGame\\": " << (button->blocksGame ? "true" : "false") << ",\\n";', 'every button writes the key (a scene that never mentions it changes bytes)', ['test_serialize'])
m('s1-codec-button-reads-false', CODEC, 'button.blocksGame = b["BlocksGame"].AsBool(true);', 'button.blocksGame = b["BlocksGame"].AsBool(false);', 'a scene written before the key makes every button click-through', ['test_serialize'])
m('s1-codec-field-reads-false', CODEC, 'field.blocksGame = f["BlocksGame"].AsBool(true);', 'field.blocksGame = f["BlocksGame"].AsBool(false);', 'a scene written before the key makes every field click-through', ['test_serialize'])
m('s1-codec-panel-reads-true', CODEC, 'panel.blocksGame = p["BlocksGame"].AsBool(false);', 'panel.blocksGame = p["BlocksGame"].AsBool(true);', 'a scene written before the key makes every panel a lid', ['test_serialize'])
m('s1-codec-button-not-read', CODEC, '        button.blocksGame = b["BlocksGame"].AsBool(true);\n', '', 'the key is written and never read', ['test_serialize', 'test_undo'])
m('s1-default-button-false', COMP, '    // itself still answers). A disabled button still blocks: it is drawn and it covers. Saved only when false.\n    bool blocksGame{true};', '    // itself still answers). A disabled button still blocks: it is drawn and it covers. Saved only when false.\n    bool blocksGame{false};', 'a new button lets the game\'s tap through', ['test_uiinput', 'test_serialize'])
m('s1-default-field-false', COMP, '    // As UIButtonComponent::blocksGame: a tap on the field is the UI\'s and not the game\'s. True by default; saved only when false.\n    bool blocksGame{true};', '    // As UIButtonComponent::blocksGame: a tap on the field is the UI\'s and not the game\'s. True by default; saved only when false.\n    bool blocksGame{false};', 'a new field lets the game\'s tap through', ['test_uiinput', 'test_serialize'])
m('s1-default-panel-true', COMP, '    // (UIInput::ResolvePointerOwner, S14). Saved only when true, so a scene without the key keeps the default.\n    bool blocksGame{false};', '    // (UIInput::ResolvePointerOwner, S14). Saved only when true, so a scene without the key keeps the default.\n    bool blocksGame{true};', 'a new panel is a lid', ['test_uiinput', 'test_serialize'])

# ---- the two call sites (spelling: held by test_simdriver's source-text case)
m('s1-app-pass-missing', APP, '        UISystem::ResolvePointerOwner(m_registry, ImGui::GetFont(), Input::MousePosition(),\n                                      Input::IsMouseButtonDown(MouseButton::Left),\n                                      Input::EffectiveCursorMode() != CursorMode::Locked);\n', '', 'the app never decides who owns the pointer', SD)
m('s1-app-pass-reads-imgui', APP, 'UISystem::ResolvePointerOwner(m_registry, ImGui::GetFont(), Input::MousePosition(),', 'UISystem::ResolvePointerOwner(m_registry, ImGui::GetFont(), glm::vec2(ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y),', 'the pass reads ImGui\'s pointer and not the engine\'s snapshot', SD)
m('s1-app-pass-ignores-button', APP, 'Input::IsMouseButtonDown(MouseButton::Left),', 'Input::IsMouseButtonDown(MouseButton::Right),', 'the pass watches the wrong button', SD)
m('s1-app-pass-ignores-lock', APP, 'Input::EffectiveCursorMode() != CursorMode::Locked);', 'true);', 'a locked cursor is on the UI', SD)
m('s1-editor-brush-unguarded', ED, 'paintTiles(registry, selectedEntity, imageHovered && !uiOwnsTheClick,', 'paintTiles(registry, selectedEntity, imageHovered,', 'a stroke that began on a HUD button paints a tile', SD)
m('s1-editor-pick-unguarded', ED, 'ImGui::IsItemClicked(ImGuiMouseButton_Left) && !uiOwnsTheClick', 'ImGui::IsItemClicked(ImGuiMouseButton_Left)', 'a click on a HUD button picks the object behind it', SD)
m('s1-editor-owner-not-read', ED, 'const bool uiOwnsTheClick = UIInput::PointerOwner(registry).owned;', 'const bool uiOwnsTheClick = false;', 'the editor never asks who owns the pointer', SD)
