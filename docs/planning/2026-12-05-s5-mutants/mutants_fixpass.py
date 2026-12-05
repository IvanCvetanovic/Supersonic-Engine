# The mutants of the review fix pass: one deliberate defect per entry, in the format of mutants.py (read by mutate.py).
# `old` must occur exactly once in `file` at the tip of the fix pass; `targets` are built, `tests` are run from the repository root.
#
# The first block REPLACES the six mutants of mutants.py whose anchors the fix pass moved (T05 had no depth guard to remove once the
# collector lost it; A03, A04, A05, A07 and U03 were respelled by the rewrite of Activation::SetActive and the UI's two gated tests):
# each respelling is the same defect against the new text, and they are the FA/FT/FU ids below. The rest hold the behaviour the pass added.
PICTURE = "script:bash tools/verify-activation.sh --exe build/SupersonicEngine"
FIX = ["test_activation", "test_prefabtree", "test_scriptabi", "test_hierarchy", "test_undo", "test_serialize", "test_uicanvas", "test_uiinput"]
ACT = ["test_activation", "test_scriptabi", "test_undo"]
SPEED = ["test_speed"]
PREFAB = ["test_prefabtree", "test_serialize", "test_hierarchy", "test_scriptabi"]
SIMD = ["test_simdriver"]
UI = ["test_activation", "test_uicanvas", "test_uiinput"]

MUTANTS = [
    # ---- Activation::SetActive and forgetDrawingHistory ---------------------------------------------------------------------
    dict(id="FA01", name="redundant-switch-on-clears-drawing-history", file="src/core/Activation.cpp",
         old='if (!registry.all_of<InactiveComponent>(entity)) return false;\n    registry.remove<InactiveComponent>(entity);',
         new='registry.remove<InactiveComponent>(entity);', targets=ACT, tests=ACT),
    dict(id="FA02", name="members-that-stay-off-forget-too", file="src/core/Activation.cpp",
         old='if (!IsActive(registry, member)) return;', new='', targets=ACT, tests=ACT),
    dict(id="FA03", name="nothing-interpolated-test-is-an-or", file="src/core/Activation.cpp",
         old='if ((transforms == nullptr || transforms->empty()) && (cameras == nullptr || cameras->empty())) return;',
         new='if ((transforms == nullptr || transforms->empty()) || (cameras == nullptr || cameras->empty())) return;', targets=ACT, tests=ACT),
    dict(id="FA14", name="nothing-interpolated-early-out-removed", file="src/core/Activation.cpp",
         old='if ((transforms == nullptr || transforms->empty()) && (cameras == nullptr || cameras->empty())) return;',
         new='(void)transforms; (void)cameras;', targets=SPEED + ACT, tests=SPEED + ACT),
    dict(id="FA04", name="leaf-shortcut-always-taken", file="src/core/Activation.cpp",
         old='if (!hasChildren) {', new='if (!hasChildren || hasChildren) {', targets=ACT, tests=ACT),
    dict(id="FA05", name="leaf-shortcut-never-taken", file="src/core/Activation.cpp",
         old='if (!hasChildren) {', new='if (false && !hasChildren) {', targets=SPEED + ACT, tests=SPEED + ACT),
    dict(id="FA06", name="leaf-scan-compares-the-child-not-the-parent", file="src/core/Activation.cpp",
         old='if (hierarchy.parent == root) {', new='if (child == root) {', targets=ACT, tests=ACT),
    dict(id="FA07", name="setactive-off-twice-emplaces-twice", file="src/core/Activation.cpp",
         old='if (registry.all_of<InactiveComponent>(entity)) return false;\n        registry.emplace<InactiveComponent>(entity);',
         new='registry.emplace<InactiveComponent>(entity);', targets=ACT, tests=ACT),
    dict(id="FA08", name="setactive-on-of-an-entity-that-is-on-reports-a-change", file="src/core/Activation.cpp",
         old='if (!registry.all_of<InactiveComponent>(entity)) return false;', new='if (!registry.all_of<InactiveComponent>(entity)) return true;', targets=ACT, tests=ACT),
    dict(id="FA09", name="setactive-on-never-removes-the-flag", file="src/core/Activation.cpp",
         old='registry.remove<InactiveComponent>(entity);\n    forgetDrawingHistory', new='forgetDrawingHistory', targets=ACT, tests=ACT),
    dict(id="FA10", name="setactive-on-forgets-only-the-root", file="src/core/Activation.cpp",
         old='TransformSystem::CollectSubtree(registry, root, subtree);\n    for (const entt::entity member : subtree) forget(member);',
         new='subtree.push_back(root);\n    for (const entt::entity member : subtree) forget(member);', targets=ACT, tests=ACT),
    dict(id="FA11", name="setactive-off-clears-drawing-history", file="src/core/Activation.cpp",
         old='registry.emplace<InactiveComponent>(entity);\n        return true;',
         new='registry.emplace<InactiveComponent>(entity);\n        if (auto* interp = registry.try_get<InterpolatedTransformComponent>(entity)) interp->captured = false;\n        return true;',
         targets=ACT, tests=ACT),
    dict(id="FA12", name="setactive-on-reports-no-change", file="src/core/Activation.cpp",
         old='forgetDrawingHistory(registry, entity);\n    return true;', new='forgetDrawingHistory(registry, entity);\n    return false;', targets=ACT, tests=ACT),
    dict(id="FA13", name="setactive-off-reports-no-change", file="src/core/Activation.cpp",
         old='registry.emplace<InactiveComponent>(entity);\n        return true;', new='registry.emplace<InactiveComponent>(entity);\n        return false;', targets=ACT, tests=ACT),
    # ---- the subtree collector -----------------------------------------------------------------------------------------------
    dict(id="FT01", name="collector-stops-at-4096-again", file="src/core/TransformSystem.cpp",
         old='out.push_back(entity);\n\n            const auto range = std::equal_range(',
         new='out.push_back(entity);\n            if (out.size() > 4096) continue;\n\n            const auto range = std::equal_range(', targets=PREFAB, tests=PREFAB),
    dict(id="FT02", name="collect-subtrees-builds-the-map-for-no-roots", file="src/core/TransformSystem.cpp",
         old='if (roots.empty()) return;', new='', targets=SPEED + PREFAB, tests=SPEED + PREFAB),
    # ---- CloneSubtree ----------------------------------------------------------------------------------------------------------
    dict(id="FC01", name="clone-of-a-ring-parents-the-copy-twice", file="src/core/EntityListCodec.cpp",
         old='registry.valid(originalParent) && inside.count(originalParent) == 0) {', new='registry.valid(originalParent)) {', targets=PREFAB, tests=PREFAB),
    dict(id="FC02", name="clone-size-limit-not-applied", file="src/core/EntityListCodec.cpp",
         old='if (source.size() > kMaxTreeEntities) {', new='if (false && source.size() > kMaxTreeEntities) {', targets=PREFAB, tests=PREFAB),
    dict(id="FC03", name="clone-size-limit-off-by-one", file="src/core/EntityListCodec.cpp",
         old='if (source.size() > kMaxTreeEntities) {', new='if (source.size() >= kMaxTreeEntities) {', targets=PREFAB, tests=PREFAB),
    # ---- SavePrefab and InstantiatePrefab --------------------------------------------------------------------------------------
    dict(id="FS01", name="save-size-limit-not-applied", file="src/core/PrefabSerializer.cpp",
         old='if (subtree.size() > EntityListCodec::kMaxTreeEntities) {', new='if (false && subtree.size() > EntityListCodec::kMaxTreeEntities) {', targets=PREFAB, tests=PREFAB),
    dict(id="FS02", name="save-size-limit-off-by-one", file="src/core/PrefabSerializer.cpp",
         old='if (subtree.size() > EntityListCodec::kMaxTreeEntities) {', new='if (subtree.size() >= EntityListCodec::kMaxTreeEntities) {', targets=PREFAB, tests=PREFAB),
    dict(id="FS03", name="save-of-a-ring-root-not-refused", file="src/core/PrefabSerializer.cpp",
         old='if (rootLink != nullptr && std::find(', new='if (false && rootLink != nullptr && std::find(', targets=PREFAB, tests=PREFAB),
    dict(id="FS04", name="save-ring-refusal-reaches-the-flat-layout", file="src/core/PrefabSerializer.cpp",
         old='if (subtree.size() > 1) {\n        const auto* rootLink', new='if (true) {\n        const auto* rootLink', targets=PREFAB, tests=PREFAB),
    dict(id="FI01", name="entities-key-that-is-not-an-array-is-a-flat-prefab", file="src/core/PrefabSerializer.cpp",
         old='if (root.Has("Entities") && !root["Entities"].IsArray()) {', new='if (false) {', targets=PREFAB, tests=PREFAB),
    dict(id="FI02", name="a-prefab-with-no-entities-key-is-refused", file="src/core/PrefabSerializer.cpp",
         old='if (root.Has("Entities") && !root["Entities"].IsArray()) {', new='if (!root["Entities"].IsArray()) {', targets=PREFAB, tests=PREFAB),
    # ---- the UI -------------------------------------------------------------------------------------------------------------------
    dict(id="FU01", name="ui-measure-skips-hidden-in-every-scene", file="src/core/UISystem.cpp",
         old='if (anyInactive && stacked.Hidden(entity)) return false;', new='if (stacked.Hidden(entity)) return false;', targets=UI, tests=UI),
    dict(id="FU02", name="ui-root-loop-skips-hidden-in-every-scene", file="src/core/UISystem.cpp",
         old='if (anyInactive && stacked.Hidden(stackEntity)) continue;', new='if (stacked.Hidden(stackEntity)) continue;', targets=UI, tests=UI),
    dict(id="FU03", name="ui-hidden-element-takes-a-row", file="src/core/UISystem.cpp",
         old='if (anyInactive && stacked.Hidden(entity)) return false;', new='', targets=UI, tests=UI),
    dict(id="FU04", name="ui-hidden-stack-is-laid-out", file="src/core/UISystem.cpp",
         old='if (anyInactive && stacked.Hidden(stackEntity)) continue;', new='', targets=UI, tests=UI),
    dict(id="FU05", name="ui-text-field-in-the-hidden-set-keeps-the-keyboard", file="src/core/UIInput.cpp",
         old='field.visible && field.enabled && !stacked.Hidden(entity) &&', new='field.visible && field.enabled &&', targets=UI, tests=UI),
    # ---- the headless host -----------------------------------------------------------------------------------------------------
    dict(id="FH01", name="headless-refuses-a-script-on-a-switched-off-entity", file="src/core/SimulationHost.cpp",
         old='if (!Activation::IsActive(m_registry, entity)) continue;', new='', targets=SIMD, tests=SIMD),
    dict(id="FH02", name="headless-skips-only-an-entity-with-its-own-flag", file="src/core/SimulationHost.cpp",
         old='if (!Activation::IsActive(m_registry, entity)) continue;', new='if (!Activation::IsActiveSelf(m_registry, entity)) continue;', targets=SIMD, tests=SIMD),
    # ---- audio -----------------------------------------------------------------------------------------------------------------------
    dict(id="FY01", name="audio-update-ignores-activation", file="src/core/AudioSystem.cpp",
         old='if (!ShouldSound(registry, entity, source, anyInactive)) {', new='(void)anyInactive; if (!source.isPlaying) {', targets=["test_activation"], tests=["test_activation"]),
    dict(id="FY02", name="audio-update-stops-the-voice-and-keeps-the-handle", file="src/core/AudioSystem.cpp",
         old='source.voice = AudioEngine::kInvalidVoice;\n            }\n            continue;', new='}\n            continue;', targets=["test_activation"], tests=["test_activation"]),
    # ---- the script queue ------------------------------------------------------------------------------------------------------------
    dict(id="FQ01", name="activations-applied-in-call-order", file="src/core/ScriptEngine.cpp",
         old='std::sort(work.activations.begin(), work.activations.end(),\n                  [](const PendingCommands::ActivationOp& a, const PendingCommands::ActivationOp& b) {\n                      if (a.active != b.active) return a.active;   // switch-ons before switch-offs\n                      return a.id < b.id;\n                  });',
         new='', targets=["test_scriptabi"], tests=["test_scriptabi"]),
    # ---- the picture check (tools/verify-activation.sh), through the script as the fix pass left it ------------------------------
    # FR01 is R08 of mutants.py, the one defect the first picture check could not see (held only a level below, by a unit test): the sun triple
    # is what the fix pass added for it. FR02 is U01 for the HUD triple. FR03 and FR04 are R01 and R07 run again, to show that the script's
    # refactor into three triples still catches what it caught.
    dict(id="FR01", name="inactive-sun-is-the-sky-in-the-picture", file="src/core/EcsUtils.hpp",
         old='if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n        const auto& light = registry.get<LightComponent>(entity);',
         new='(void)anyInactive; const auto& light = registry.get<LightComponent>(entity);', targets=["SupersonicEngine"], tests=[PICTURE]),
    dict(id="FR02", name="ui-inactive-entities-not-seeded-in-the-picture", file="src/core/UISystem.cpp",
         old='for (const entt::entity root : registry.view<const InactiveComponent>()) {', new='for (const entt::entity root : std::vector<entt::entity>{}) {',
         targets=["SupersonicEngine"], tests=[PICTURE]),
    dict(id="FR03", name="draw-gather-draws-inactive", file="src/core/RenderSystem.cpp",
         old='if (!renderable.isVisible) continue;\n        if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n\n        const GpuMesh* mesh = meshes.Get(renderable.meshID);\n        if (!mesh || mesh->indexCount == 0) continue;\n\n        glm::vec3 worldMin, worldMax;\n        Frustum::TransformAABB(world.matrix, renderable.localBoundsMin, renderable.localBoundsMax,',
         new='(void)anyInactive; if (!renderable.isVisible) continue;\n\n        const GpuMesh* mesh = meshes.Get(renderable.meshID);\n        if (!mesh || mesh->indexCount == 0) continue;\n\n        glm::vec3 worldMin, worldMax;\n        Frustum::TransformAABB(world.matrix, renderable.localBoundsMin, renderable.localBoundsMax,',
         targets=["SupersonicEngine"], tests=[PICTURE]),
    dict(id="FR04", name="inactive-camera-is-the-primary-in-the-picture", file="src/core/EcsUtils.hpp",
         old='if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n        if (registry.get<CameraComponent>(entity).isPrimary) return entity;',
         new='(void)anyInactive; if (registry.get<CameraComponent>(entity).isPrimary) return entity;', targets=["SupersonicEngine"], tests=[PICTURE]),
    dict(id="FR05", name="scene-bounds-include-inactive", file="src/core/RenderSystem.cpp",
         old='if (!renderable.isVisible) continue;\n        if (anyInactive && !Activation::IsActive(registry, entity)) continue;\n\n        const GpuMesh* mesh = meshes.Get(renderable.meshID);\n        if (!mesh || mesh->indexCount == 0) continue;\n\n        glm::vec3 worldMin, worldMax;\n        Frustum::TransformAABB(world.matrix',
         new='(void)anyInactive; if (!renderable.isVisible) continue;\n\n        const GpuMesh* mesh = meshes.Get(renderable.meshID);\n        if (!mesh || mesh->indexCount == 0) continue;\n\n        glm::vec3 worldMin, worldMax;\n        Frustum::TransformAABB(world.matrix',
         targets=["SupersonicEngine"], tests=[PICTURE]),
]
