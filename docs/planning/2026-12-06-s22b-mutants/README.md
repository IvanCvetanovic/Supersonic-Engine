# S22b mutants

Each `.patch` here is one deliberate defect in `src/`, made against the code of card S22b (`git apply` them at the root of a scratch worktree of the tip the card's "As built (running)" names), so that the owner can replay what the card says caught it, or did not. A gate that cannot fail proves nothing, and a mutant that no gate catches is a finding. 109 were made, one at a time (`mutants.py` is the specification: the file, the text replaced, what replaces it, the suites it is held against), and a second kind of check follows the table: every statement of the functions the card created was deleted in turn.

Replay one in a scratch worktree, never in the working tree (the runner refuses any folder that is not `/tmp/...mut...`):

```bash
git worktree add --detach /tmp/w1-mut-s22b <the tip>
cd <the tip's checkout>/docs/planning/2026-12-06-s22b-mutants
python3 mutate_fast.py /tmp/w1-mut-s22b mutants.py /tmp/s22b-out E11 E21     # ids; none runs all
git -C /tmp/w1-mut-s22b worktree remove --force /tmp/w1-mut-s22b
```

`mutate_fast.py` compiles ONE translation unit at -O0 and links it, first, ahead of `libSupersonicCore.a` of a Release build of the same tree (`MUT_LIB`, `MUT_GLFW`), with the suites' own objects, and runs each named suite from the worktree's root: seconds a mutant, where a rebuild is minutes. Its first act is a CONTROL: the unmutated unit must pass every suite it is held against, or the run says so and stops. `results-first-pass.tsv` is the first run (against `c73901f`); `results-final.tsv` is the rerun of every one that was not caught, after the cases below were added. The paths in the scripts are the cloud box's.

## The mutants

Ids: G `ColliderGeometry`, E `ColliderEdit`, R `Raycast`, Z `ColliderGizmo`, L `EditorLayer` and `InspectorPanel`.

| Id | Defect | First pass | Final | Held by |
|---|---|---|---|---|
| G01 | box centre ignores center | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 336 failures) |
| G02 | box half extent ignores scale | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 338 failures) |
| G03 | sphere radius from the X column | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 869 failures) |
| G04 | capsule radius from X only | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 690 failures) |
| G05 | capsule half height not held at the radius | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| G06 | axes not normalised | CAUGHT | CAUGHT | test_collideredit (exit 1, 5865 checks, 3592 failures) |
| G07 | no identity axis for a flat column | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| G08 | box trigger never reported | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 4 failures); test_debugdraw (exit 1, 346 checks, 1 failures) |
| G09 | capsule description forgets the trigger | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 4 failures) |
| G10 | sphere before capsule | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures); test_debugdraw (exit 1, 346 checks, 1 failures) |
| G11 | capsule straight section is the whole half height | CAUGHT | CAUGHT | test_collideredit (exit 1, 11617 checks, 1688 failures) |
| G12 | hull before heightfield | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures); test_debugdraw (exit 1, 346 checks, 1 failures) |
| E01 | aligned handles are the ones offered | CAUGHT | CAUGHT | test_collideredit (exit 1, 10975 checks, 40 failures) |
| E02 | handles behind the camera offered | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E03 | face handle halfway to the face | CAUGHT | CAUGHT | test_collideredit (exit 1, 11440 checks, 9 failures) |
| E04 | radius handle along an axis not across the view | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 16 failures) |
| E05 | no corners in a 2D view | CAUGHT | CAUGHT | test_collideredit (exit 1, 11398 checks, 7 failures) |
| E06 | corners in a tilted view | CAUGHT | CAUGHT | test_collideredit (exit 1, 11441 checks, 4 failures) |
| E07 | capsule top handle at the centre | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 5 failures) |
| E08 | a flat axis still has a handle | MISSED | CAUGHT | test_collideredit (exit 1, 11439 checks, 1 failures) |
| E10 | face drag starts from zero | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 6 failures) |
| E11 | face size ignores the axis scale | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 13 failures) |
| E12 | face centre moves the whole distance | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 12 failures) |
| E13 | face centre ignores which face | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| E14 | face size not clamped | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| E15 | clamped face moves the centre by the unclamped amount | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| E16 | a parallel ray is not refused | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| E17 | line parameter sign flipped | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 27 failures) |
| E18 | snap ignored | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 4 failures) |
| E19 | snap rounds down | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E20 | sphere radius from the X scale | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 4 failures) |
| E21 | radius jumps to the pointer distance | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 4 failures) |
| E22 | capsule radius from the X scale | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E23 | capsule radius measured from the axis in 3D | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E23b | capsule radius measured from the centre | (added after the first pass) | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E24 | capsule end centre ignores which end | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| E25 | capsule height starts from the component | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| E26 | capsule height not clamped | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 4 failures) |
| E27 | corner second axis moves by the first | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 3 failures) |
| E28 | corner centre does not follow | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 7 failures) |
| E29 | a drag writes whatever the collider has become | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E30 | an invalid state is applied | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E31 | nearest handle ignores its radius | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 3 failures) |
| E32 | a handle of the wrong kind begins a drag | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| E33 | a grazing ray meets the plane a long way off | (added after the first pass) | CAUGHT | test_collideredit (exit 1, 11437 checks, 3 failures) |
| E34 | a corner across a flat axis begins | (added after the first pass) | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E40 | screen y mirrored | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 442 failures) |
| E41 | a point behind the eye projects | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E42 | segment not clipped at its first end | CAUGHT | CAUGHT | test_collideredit (exit 1, 11453 checks, 22 failures) |
| E43 | segment clipped at w zero | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 4 failures) |
| E44 | segment clipped after the divide | CAUGHT | CAUGHT | test_collideredit (exit 1, 11453 checks, 26 failures) |
| E45 | a segment wholly behind is drawn | CAUGHT | CAUGHT | test_collideredit (exit 1, 11453 checks, 18 failures) |
| E46 | rectangle clip keeps the later entry | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 8 failures) |
| E47 | rectangle clip never refuses | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E50 | fit leaves a thin axis at zero | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E51 | fit ignores keep depth | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E52 | fit does not recentre x | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 4 failures) |
| E53 | fit keep depth still moves the centre | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| E54 | sphere fit counts the depth in 2D | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E55 | capsule fit takes the wrong height | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E56 | reset center box does nothing | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E57 | reset center capsule does nothing | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| E58 | box outline loses edges | CAUGHT | CAUGHT | test_collideredit (exit 1, 10949 checks, 20 failures) |
| E59 | sphere outline too small | CAUGHT | CAUGHT | test_collideredit (exit 1, 10669 checks, 432 failures) |
| E60 | capsule cap arcs turn inward | CAUGHT | CAUGHT | test_collideredit (exit 1, 10821 checks, 332 failures) |
| E61 | capsule loses two side lines | CAUGHT | CAUGHT | test_collideredit (exit 1, 11309 checks, 8 failures) |
| E62 | capsule second ring kept when it is a ball | CAUGHT | CAUGHT | test_collideredit (exit 1, 11581 checks, 1 failures) |
| E63 | shadowed includes the effective capsule | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| E64 | a hull outline for a shadowed hull | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| E65 | effective of no entity not guarded | MISSED | EQUIVALENT | equivalent: EnTT 3.13 answers `all_of` for a null or a destroyed entity with false, so the guard is belt and braces (as S22a found for `registry.valid()` in `ContactPoint`); it stays |
| R01 | pick ignores a box centre | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 3 failures) |
| R02 | pick ignores a sphere centre | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 2 failures) |
| R03 | pick has no capsule bounds | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 3 failures) |
| R04 | capsule bounds without the cap | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 2 failures) |
| R05 | collider only picks a switched off entity | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 2 failures) |
| R06 | collider only sphere ignores the scale | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 2 failures) |
| R07 | collider only capsule is a sphere | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 1 failures) |
| R08 | collider only is always on | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 3 failures) |
| R09 | sphere behind the ray is hit | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 1 failures) |
| R10 | capsule without its side | CAUGHT | CAUGHT | test_raycast (exit 1, 483 checks, 123 failures) |
| R11 | capsule without its top cap | CAUGHT | CAUGHT | test_raycast (exit 1, 542 checks, 31 failures) |
| R12 | capsule side not cut at the end planes | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 73 failures) |
| R14 | distance is the far side | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 1 failures) |
| R15 | collider only tests drawables too | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 2 failures) |
| R16 | a zero scale box is picked | MISSED | EQUIVALENT | equivalent: with the guard gone a zero-volume matrix inverts to infinities and NaN, which fall out of `IntersectRayAABB`'s and the distance's comparisons, so the entity is still not picked; the guard (the first pass's own, moved) stays as the cheap way to say it |
| R17 | only the solvers first collider kind is picked | CAUGHT | CAUGHT | test_raycast (exit 1, 547 checks, 2 failures) |
| Z01 | a trigger is drawn as solid | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 4 failures) |
| Z02 | a switched off collider is drawn as on | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| Z03 | a shadowed collider is not drawn | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| Z04 | a shadowed collider is drawn bright | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 4 failures) |
| Z05 | play has handles | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| Z06 | ctrl does not snap | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| Z07 | a drag survives a new selection | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| Z08 | the outline is not clipped to the viewport | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| Z09 | the pointer need not be over the viewport | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| Z10 | a held button grabs a handle | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| Z11 | the hovered handle is not lit | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| Z12 | the dragged handle is not the lit one | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| Z13 | a release leaves the drag on | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 6 failures) |
| Z14 | the drag does not write | CAUGHT | CAUGHT | test_collideredit (exit 1, 11437 checks, 8 failures) |
| Z15 | the outline is not drawn from the camera near plane | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| L01 | a click on a handle also picks | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 2 failures) |
| L02 | collider only picking never asked for | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| L03 | the C key does nothing | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 3 failures) |
| L04 | the transform gizmo stays with the collider tool | MISSED | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| L07 | a stale imguizmo answer blocks a pick in the collider tool | (added after the first pass) | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| L08 | w does not leave the collider tool | (added after the first pass) | CAUGHT | test_collideredit (exit 1, 11437 checks, 1 failures) |
| L05 | fit ignores the 2D view | MISSED | NOT CAUGHT (no suite runs it) | held by the editor checklist of the handoff, by a person, and by nothing in the cloud |
| L06 | the collider tool draws in play with handles | MISSED | NOT CAUGHT (no suite runs it) | held by the editor checklist of the handoff, by a person, and by nothing in the cloud |

## The statement-deletion sweep

`sweep.py` (S5's runner with S22b's paths) replaces ONE statement at a time with `;` in the functions the card created, compiles that one translation unit alone and links it FIRST against the Release archive, and runs the suites that read it; a suite that fails, crashes or times out KILLS the statement, one that passes lets it SURVIVE, and a statement whose removal does not compile or link (a declaration, mostly) is not a mutant. `run-sweeps.sh` is the first look; `run-sweeps-second.sh` the second, after the cases the first asked for (the survivors of the first, and ColliderEdit.cpp whole, since its lines moved). The rows are in `sweep-first/` and `sweep-second/`.

| File | First look: statements | killed | survived | not mutants | Second look: re-run | killed now | still survive |
|---|---|---|---|---|---|---|---|
| src/core/ColliderGeometry.cpp | 67 | 30 | 6 | 31 | 6 | 4 | 2 |
| src/editor/ViewportTool.cpp | 5 | 4 | 0 | 1 | - | - | - |
| src/core/Raycast.cpp (the new functions and PickEntity) | 49 | 19 | 2 | 28 | 2 | 1 | 1 |
| src/editor/ColliderGizmo.cpp | 61 | 19 | 16 | 26 | 16 | 9 | 7 |
| src/core/DebugDraw.cpp (EmitColliderOf and the loop it was split from) | 32 | 12 | 7 | 13 | 7 | 1 | 6 |
| src/editor/ColliderEdit.cpp | 302 | 140 | 54 | 108 | 297 | 159 | 30 |
| **all** | 516 | 224 | 85 | 207 | | | |

**What still survives, and why each is unobservable** (read in the code, not assumed; each survivor of the second look is one of these):

- **Guards that overlap**, each caught by another when one is deleted, and asked together by `testDegenerateMouseRaysWriteNothing` (with all of them gone it would write): `lineParam`'s and `planeHit`'s no-direction and non-finite tests, `planeHit`'s overflow test, `ApplyDrag`'s four `std::isfinite` tests, `ProjectSegment`'s `isfinite` on the two clip distances (the screen test behind it).
- **`valid()` guards that EnTT 3.13 makes redundant** (`try_get` and `all_of` on a null or destroyed entity answer null and false): `Effective`, `FitToBounds`, `ResetCenter`, `Outline`, `ColliderGeometry::Describe`, and the null checks of the sphere and the capsule in `ApplyDrag` after the kind check. The same finding S22a recorded for `ContactPoint`.
- **`break` at the end of a switch** whose next label is `default: break;` (nine): falling through does nothing.
- **Early-outs that only save work**: `Shadowed` for an entity with no collider (it has none to shadow), `EmitColliders`' and `EmitColliderOf`'s `kind == None` (the switch does nothing for it), `IntersectRayCapsule`'s degenerate-segment return (the maths gives the same interval).
- **State reset when a drag ends** (`m_drag`, `m_dragEntity`, twice each): nothing reads either until the next begin sets both. `m_hovered = -1` inside the dragging branch: reset at the top of `Draw` already.
- **`handle.role = Face`** (the default), **`settings.throughGeometry = true`** (the default), **`clipA.w = minW`** (exact to 1e-7 without it: a rounding-level statement), **the terrain cache trims** (`HeightfieldCache::Trim` drops only past the cache's cap), **the corner's plane point** (in an orthographic view both hits move by the same shift, which a drag measured from where it began cannot see), **`ColliderGizmo`'s shadowed `Editable` test and its `ProjectPoint` guard** (`Outline` refuses a shadowed hull; `HandlesFor` has already refused a handle that does not project).

