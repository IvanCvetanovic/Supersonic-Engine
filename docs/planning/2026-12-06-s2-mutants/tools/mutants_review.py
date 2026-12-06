# The mutants of the review pass of S2: (id, file, old, new, what it breaks). Each is applied to the scratch worktree, built, and the ten suites that can see S2 are run; the harness records which fail.
# The old strings are those of the sources at the tip of the review pass (the commit that carries this folder), not those of mutants.py (the first S2 commit).
CC = 'src/core/CharacterController.cpp'
CS = 'src/core/ContactSurface.cpp'
EI = 'src/core/EntityIds.cpp'
CODEC = 'src/core/ComponentCodec.cpp'
PL = 'plugins/sample_scripts/SampleScripts.cpp'

M = []
def m(id, file, old, new, what):
    M.append(dict(id=id, file=file, old=old, new=new, what=what))

# ---- ties by stable id
m('R01', EI, 'if (first != kNone && second != kNone) return first < second;', 'if (first != kNone && second != kNone) return first > second;', 'two ids are ordered the wrong way round')
m('R02', EI, 'return first != kNone;   // an id comes before none', 'return first == kNone;   // an id comes before none', 'an entity with no id comes before one with an id')
m('R03', EI, 'return entt::to_entity(a) < entt::to_entity(b);\n}', 'return entt::to_entity(a) > entt::to_entity(b);\n}', 'two entities with no id are ordered by the higher index')
m('R04', CC, 'if (scratch.size() == kTieCandidates && scratch.back().distance <= scratch.front().distance + kTieDistance) {', 'if (false && scratch.size() == kTieCandidates && scratch.back().distance <= scratch.front().distance + kTieDistance) {', 'a tie of more than eight is never asked for in full')
m('R05', CC, 'PhysicsSystem::ShapeCastAll(registry, at, motion, filter, options, scratch, 0);', 'PhysicsSystem::ShapeCastAll(registry, at, motion, filter, options, scratch, kTieCandidates);', 'the second ask is the same eight')
m('R06', CC, '} else if (EntityIds::Before(registry, a.entity, b.entity)) {', '} else if (EntityIds::Before(registry, b.entity, a.entity)) {', 'the tie of the cast goes to the HIGHER entity')
m('R07', CC, 'bool lower(entt::entity a, entt::entity b) const { return EntityIds::Before(*registry, a, b); }', 'bool lower(entt::entity a, entt::entity b) const { return entt::to_entity(a) < entt::to_entity(b); }', 'the floor and wall ties of the Move are the index again')
m('R08', CS, 'if (ids != nullptr) return EntityIds::Before(*ids, a, b);', 'if (false) return EntityIds::Before(*ids, a, b);', 'Classify ignores the registry it was given')
m('R09', CODEC, 'controller.maxSlides = asI32(c["MaxSlides"].AsNumber(4.0));', 'controller.maxSlides = static_cast<int>(c["MaxSlides"].AsFloat(4.0f));', 'MaxSlides is a float-to-int cast again')

# ---- TrySetHeight
m('R10', CC, 'transform->position = oldPosition + up * (reachDown(grown, up) - reachDown(before, up));', 'transform->position = oldPosition + up * ((newHeight - old) * 0.5f);', 'the feet move by half the change in the collider\'s own units (wrong under a scale)')
m('R11', CC, '        state.lastPosition = transform->position;\n        if (state.floorEntity != entt::null && registry.valid(state.floorEntity)) {', '        if (state.floorEntity != entt::null && registry.valid(state.floorEntity)) {', 'a crouch is a teleport: the next Move carries nothing')
m('R12', CC, 'if (finite3(shifted)) state.floorLocalPoint += shifted;', 'if (finite3(shifted)) { static_cast<void>(shifted); }', 'the floor point the carry starts from stays where the character WAS')
m('R13', CC, 'if (hit.depth <= kRestSlack || std::binary_search(partners.begin(), partners.end(), hit.entity) || isDescendantOf(registry, hit.entity, entity)) continue;', 'if (std::binary_search(partners.begin(), partners.end(), hit.entity) || isDescendantOf(registry, hit.entity, entity)) continue;', 'a touch is an overlap: a character on its floor cannot stand up')
m('R14', CC, 'if (newHeight * scaleUp < 2.0f * capsule->radius * scaleLateral) return false;', 'if (newHeight < 2.0f * capsule->radius) return false;', 'the refusal of a short height is the collider\'s own units, not the world capsule\'s')
m('R15', CC, '    if (hasParent(registry, entity)) return false;\n    if (!std::isfinite(newHeight)) return false;', '    if (!std::isfinite(newHeight)) return false;', 'a parented capsule is resized')
m('R16', CC, 'if (hit.depth <= kRestSlack ||', 'if (hit.depth <= 0.5f ||', 'any overlap under half a metre is a touch: a low roof does not refuse standing up')
m('R17', CC, 'isDescendantOf(registry, hit.entity, entity)) continue;', 'false) continue;', 'a hat child refuses standing up')

# ---- refusals and the warn-once memory
m('R18', CC, ' || !finiteShape(shape)) {', ' || (false && !finiteShape(shape))) {', 'a collider that is not a number is not refused')
m('R19', CC, '!std::isfinite(glm::length(remaining)) ||', '', 'a motion whose length overflows is not refused')
m('R20', CC, ' || !std::isfinite(glm::length(carry))', '', 'a carry whose length overflows is not refused')
m('R21', CC, '!std::isfinite(glm::length(wanted)) ||', '', 'a velocity whose length overflows with a tiny tick is not refused')
m('R22', CC, ' || !std::isfinite(glm::length(start))', '', 'a start position whose length overflows is not refused')
m('R23', CC, 'if (warned().size() >= kMaxWarned) warned().clear();', 'if (warned().size() > kMaxWarned) warned().clear();', 'the memory of warnings holds 65, not 64')
m('R24', CC, '| (generation << 8) |', '| ((generation * 0ull) << 8) |', 'the memory of warnings is not keyed by the scene')
m('R25', CC, 'if (warned().size() >= kMaxWarned) warned().clear();\n    warned().insert(key);', 'warned().insert(key);', 'the memory of warnings is not bounded')

# ---- the character's own parts
m('R26', CC, '    if (state->registry != nullptr && isDescendantOf(*state->registry, candidate.entity, state->mover)) return false;\n', '', 'a solid child of the character is an obstacle to it')
m('R27', CC, 'if (hierarchy->parent == ancestor) return true;', 'if (hierarchy->parent == ancestor && depth == 0) return true;', 'a grandchild of the character is an obstacle to it')
m('R28', CC, 'for (int depth = 0; depth < 64; ++depth) {\n        const auto* hierarchy', 'for (int depth = 0; depth < 1; ++depth) {\n        const auto* hierarchy', 'the walk up the parents stops at the first')

# ---- the edge of the floor
m('R29', CC, '<= kFootBand) return false;', '<= -1.0f) return false;', 'the edge of the floor is a wall again (a box stops at every seam)')
m('R30', CC, 'std::fabs(glm::dot(candidate.normal, state->up)) <= kVerticalFace) {', 'std::fabs(glm::dot(candidate.normal, state->up)) <= 2.0f) {', 'any contact at the bottom plane is the floor\'s edge (a ramp\'s foot, a lip)')
m('R31', CC, 'if (!candidate.startsOverlapping && std::fabs(', 'if (std::fabs(', 'an overlap at the bottom plane is the floor\'s edge too')
m('R32', CC, 'const glm::vec3 centreAtHit = state->castShape.centre + state->castDirection * candidate.distance;', 'const glm::vec3 centreAtHit = state->castShape.centre;', 'the lowest plane is taken where the cast started, not where it hit')
m('R33', CC, 'if (glm::dot(candidate.point, state->up) - lowest <= kFootBand) return false;', 'if (std::fabs(glm::dot(candidate.point, state->up) - lowest) <= kFootBand) return false;', 'a contact below the lowest plane is not the floor\'s edge')

# ---- the carry as a motion of its own
m('R34', CC, '        caster.accept.ignored = state.floorEntity;\n', '', 'the carry is cast with the floor it comes from (the rider overshoots on a rising lift)')
m('R35', CC, 'position += carry * (std::min(blocked.distance, glm::length(carry)) / glm::length(carry));', 'position += carry;', 'a carry that meets a wall goes through it')
m('R36', CC, '            touched.note(ContactSurface::KindOf(blocked.normal, up, cosSlope), blocked.normal, blocked.entity, up);\n        }\n    }', '        }\n    }', 'a carry that meets a wall does not report it')
m('R37', CC, '    if (glm::length(carry) >= kMinMotion) {', '    if (glm::length(carry) >= 1.0f) {', 'a carry under a metre is not applied')
m('R38', CC, '        caster.accept.ignored = entt::null;\n        if (!blocked.hit) {', '        if (!blocked.hit) {', 'the carry\'s floor stays ignored for the character\'s own motion (it falls through the floor)')
m('R39', CC, 'state.floorVelocity = carry / dt;', 'state.floorVelocity = carry;', 'floorVelocity is a displacement, not a velocity')
m('R40', CC, 'state.floorVelocity = carry / dt;', 'state.floorVelocity = glm::vec3(0.0f);', 'floorVelocity is zero (on the tick it leaves the floor, and while riding)')

# ---- the slope speed and the locked step
m('R41', CC, 'wanted = lockOut(along);', 'wanted = lockOut(along + up * rise);', 'the downward vertical wish is counted twice on a slope')
m('R43', CC, 'const bool canStep = stepHeight > 0.0f && lockOut(up) == up;', 'const bool canStep = stepHeight > 0.0f;', 'a character locked along up steps')
m('R44', CC, 'const bool canStep = stepHeight > 0.0f && lockOut(up) == up;', 'const bool canStep = lockOut(up) == up;', 'a step height of 0 does not switch the step off')

# ---- the sample plugin
m('R45', PL, 'data->param(data->opaque, self, "cut", 0.5f)', 'data->param(data->opaque, self, "cut", 0.6f)', 'the default cut of a released jump is 0.6')
