#!/usr/bin/env python3
"""Writes README.md from mutants.py, the mutation results and the sweep results.

usage: gen_readme.py <results-first-pass.tsv> <results-final.tsv> <results-review-pass.tsv> <sweep dir holding *.tsv> <out README.md>
"""
import os
import sys

first_path, final_path, review_path, sweep_dir, out_path = sys.argv[1:6]
ns = {}
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "mutants.py")).read(), ns)
spec = {m["id"]: m for m in ns["MUTANTS"]}


def read(path):
    rows = {}
    for line in open(path):
        cols = line.rstrip("\n").split("\t")
        if len(cols) >= 3:
            rows[cols[0]] = cols
    return rows


first = read(first_path)
final = read(final_path)
review = read(review_path)
EQUIVALENT = {
    "E65": "equivalent: EnTT 3.13 answers `all_of` for a null or a destroyed entity with false, so the guard is belt and braces (as S22a found for `registry.valid()` in `ContactPoint`); it stays",
    "R16": "equivalent: with the guard gone a zero-volume matrix inverts to infinities and NaN, which fall out of `IntersectRayAABB`'s and the distance's comparisons, so the entity is still not picked; the guard (the first pass's own, moved) stays as the cheap way to say it",
}
EQUIVALENT["E81"] = "equivalent: for a start exactly equal to the minimum the floor is the start or the minimum, which are the same number"
EQUIVALENT["L14"] = "equivalent in result: without the early-out `ReleaseTransformGizmo` does Enable(false) and Enable(true) on every frame the collider tool is the tool, which ends nothing that was not in use and puts the switch back; the early-out saves the calls"
NO_SUITE = {"L05", "L06", "L10"}
NOTES = [
    "**Guards that overlap**, each caught by another when one is deleted, and asked together by `testDegenerateMouseRaysWriteNothing` (with all of them gone it would write): `lineParam`'s and `planeHit`'s no-direction and non-finite tests, `planeHit`'s overflow test, `ProjectSegment`'s `isfinite` on the two clip distances (the screen test behind it). (The first pass listed `ApplyDrag`'s `std::isfinite` tests here too, as asked together by `testDegenerateMouseRaysWriteNothing`; the review pass found that false: all five deleted together were MISSED, since that case's rays are refused by `lineParam` and `planeHit` before the size is computed, and a finite pointer that is a very long way off is what reaches them. `testASizeThatOverflowsIsRefusedAndNothingIsWritten` asks for it; E87 to E91 are the five deletions, CAUGHT.)",
    "**`valid()` guards that EnTT 3.13 makes redundant** (`try_get` and `all_of` on a null or destroyed entity answer null and false): `Effective`, `FitToBounds`, `ResetCenter`, `Outline`, `ColliderGeometry::Describe`, and the null checks of the sphere and the capsule in `ApplyDrag` after the kind check. The same finding S22a recorded for `ContactPoint`.",
    "**`break` at the end of a switch** whose next label is `default: break;` (nine): falling through does nothing.",
    "**Early-outs that only save work**: `Shadowed` for an entity with no collider (it has none to shadow), `EmitColliders`' and `EmitColliderOf`'s `kind == None` (the switch does nothing for it), `IntersectRayCapsule`'s degenerate-segment return (the maths gives the same interval).",
    "**State reset when a drag ends** (`m_drag`, `m_dragEntity`, twice each): nothing reads either until the next begin sets both. `m_hovered = -1` inside the dragging branch: reset at the top of `Draw` already.",
    "**`handle.role = Face`** (the default), **`settings.throughGeometry = true`** (the default), **`clipA.w = minW`** (exact to 1e-7 without it: a rounding-level statement), **the terrain cache trims** (`HeightfieldCache::Trim` drops only past the cache's cap), **the corner's plane point** (in an orthographic view both hits move by the same shift, which a drag measured from where it began cannot see), **`ColliderGizmo`'s shadowed `Editable` test and its `ProjectPoint` guard** (`Outline` refuses a shadowed hull; `HandlesFor` has already refused a handle that does not project).",
]

REVIEW_SURVIVORS = [
    "**The five `std::isfinite` tests of `ApplyDrag`** (lines 316, 333, 351, 358, 368) SURVIVED the sweep of the unfixed suite, and so did all five deleted together (a one-off, `A01`: its patch is in this folder and is not in `mutants.py`, whose form is one replacement; MISSED against 16140 checks, CAUGHT with 9 failures against 16175). A real gap, not a redundancy: they are the only guard against a size that overflows after `lineParam` and `planeHit` have accepted a finite point. Closed by `testASizeThatOverflowsIsRefusedAndNothingIsWritten` (commit 795b680); E87 to E91 are the same five deletions as mutants, CAUGHT, and A01 is CAUGHT with 9 failures.",
    "**`if (sphere == nullptr) return false;` (349) and `if (capsule == nullptr) return false;` (356)** in `ApplyDrag`'s `Radius` case: unobservable, `Effective(registry, entity) != state.kind` has already refused the call, and `Effective` answers Sphere or Capsule only for an entity that has the component. The same family as the first note's `valid()` guards; they stay as the cheap statement of what the next line needs.",
    "**`if (!ImGuizmo::IsUsingAny()) return;` (ViewportTool.cpp 32)** is mutant L14, equivalent in result: without it `ReleaseTransformGizmo` does `Enable(false)` and `Enable(true)` on every frame the collider tool is the tool, which ends nothing that was not in use and puts the switch back.",
]
lines = []
lines.append("# S22b mutants\n")
lines.append("Each `.patch` here is one deliberate defect in `src/`, made against the code of card S22b (`git apply` them at the root of a scratch worktree of the tip the card's \"As built (running)\" names), so that "
             "the owner can replay what the card says caught it, or did not. A gate that cannot fail proves nothing, and a mutant that no gate catches is a finding. "
             "%d were made, one at a time (`mutants.py` is the specification: the file, the text replaced, what replaces it, the suites it is held against): 109 for the card, and the review and fix pass "
             "added %d for what it changed (E70 to E91, Z16, L10 to L14) and moved the anchors of four (E14, E20, E22, E26). A second kind of check follows the table: every statement of the functions the card created "
             "was deleted in turn.\n" % (len(spec), len(spec) - 109))
lines.append("Replay one in a scratch worktree, never in the working tree (the runner refuses any folder that is not `/tmp/...mut...`):\n")
lines.append("```bash\ngit worktree add --detach /tmp/w1-mut-s22b <the tip>\ncd <the tip's checkout>/docs/planning/2026-12-06-s22b-mutants\n"
             "python3 mutate_fast.py /tmp/w1-mut-s22b mutants.py /tmp/s22b-out E11 E21     # ids; none runs all\n"
             "git -C /tmp/w1-mut-s22b worktree remove --force /tmp/w1-mut-s22b\n```\n")
lines.append("`mutate_fast.py` compiles ONE translation unit at -O0 and links it, first, ahead of `libSupersonicCore.a` of a Release build of the same tree (`MUT_LIB`, `MUT_GLFW`), "
             "with the suites' own objects, and runs each named suite from the worktree's root: seconds a mutant, where a rebuild is minutes. Its first act is a CONTROL: the unmutated unit must pass "
             "every suite it is held against, or the run says so and stops. `results-first-pass.tsv` is the first run (against `c73901f`); `results-final.tsv` is the rerun of every one that was not caught, "
             "after the cases below were added (at `6b62685`). `results-review-pass.tsv` is the review and fix pass's run of ALL of them against the fixed code and its larger suite; the "
             "patches in this folder are the ones that run wrote, and apply to the tip the card's \"As built\" names for the review pass. The paths in the scripts are the cloud box's.\n")
lines.append("## The mutants\n")
lines.append("Ids: G `ColliderGeometry`, E `ColliderEdit`, R `Raycast`, Z `ColliderGizmo`, L `EditorLayer` and `InspectorPanel`.\n")
lines.append("| Id | Defect | First pass | Final (at 6b62685) | Review pass | Held by (review pass) |\n|---|---|---|---|---|---|")
for mid, m in spec.items():
    new_in_review = mid not in final and mid not in first
    f = first.get(mid, ["", "", "-" if new_in_review else "(added after the first pass)", ""])
    g = final.get(mid, f)
    r = review.get(mid, ["", "", "NOT RUN", ""])
    held = r[3].replace("|", "/")[:150]
    verdict_first = f[2]
    verdict_final = "-" if new_in_review else g[2]
    verdict_review = r[2]
    if mid in EQUIVALENT and verdict_review != "CAUGHT":
        verdict_review = "EQUIVALENT"
        held = EQUIVALENT[mid]
    if mid in NO_SUITE and verdict_review != "CAUGHT":
        verdict_review = "NOT CAUGHT (no suite runs it)"
        held = "held by the editor checklist of the handoff, by a person, and by nothing in the cloud"
    lines.append("| %s | %s | %s | %s | %s | %s |" % (mid, m["name"].replace("-", " "), verdict_first, verdict_final, verdict_review, held))
lines.append("")
lines.append("## The statement-deletion sweep\n")
lines.append("`sweep.py` (S5's runner with S22b's paths) replaces ONE statement at a time with `;` in the functions the card created, compiles that one translation unit alone and links it FIRST against "
             "the Release archive, and runs the suites that read it; a suite that fails, crashes or times out KILLS the statement, one that passes lets it SURVIVE, and a statement whose removal does not compile "
             "or link (a declaration, mostly) is not a mutant. `run-sweeps.sh` is the first look; `run-sweeps-second.sh` the second, after the cases the first asked for (the survivors of the first, "
             "and ColliderEdit.cpp whole, since its lines moved). The rows are in `sweep-first/` and `sweep-second/`.\n")
lines.append("| File | First look: statements | killed | survived | not mutants | Second look: re-run | killed now | still survive |\n|---|---|---|---|---|---|---|---|")
def counts(path):
    if not os.path.exists(path):
        return None
    rows = [l.rstrip("\n").split("\t") for l in open(path)]
    return (len(rows), sum(1 for r in rows if r[1] == "KILLED"), sum(1 for r in rows if r[1] == "SURVIVED"), sum(1 for r in rows if r[1].startswith("NOFIT")))
names = [("geometry", "src/core/ColliderGeometry.cpp"), ("viewporttool", "src/editor/ViewportTool.cpp"), ("raycast", "src/core/Raycast.cpp (the new functions and PickEntity)"),
         ("gizmo", "src/editor/ColliderGizmo.cpp"), ("debugdraw", "src/core/DebugDraw.cpp (EmitColliderOf and the loop it was split from)"), ("edit", "src/editor/ColliderEdit.cpp")]
total_first = [0, 0, 0, 0]
for label, title in names:
    f = counts(os.path.join(sweep_dir, "sweep-first", label + ".tsv"))
    g = counts(os.path.join(sweep_dir, "sweep-second", label + ".tsv"))
    if f is None:
        continue
    for i in range(4):
        total_first[i] += f[i]
    second = "%d | %d | %d" % (g[0], g[1], g[2]) if g else "- | - | -"
    lines.append("| %s | %d | %d | %d | %d | %s |" % (title, f[0], f[1], f[2], f[3], second))
lines.append("| **all** | %d | %d | %d | %d | | | |" % tuple(total_first))
lines.append("")
lines.append("**What still survives, and why each is unobservable** (read in the code, not assumed; each survivor of the second look is one of these):\n")
for note in NOTES:
    lines.append("- " + note)
lines.append("")
review_sweeps = [("edit", "src/editor/ColliderEdit.cpp, the statements the review pass changed or added (`BeginDrag`'s two remembered numbers, `ApplyDrag`'s clamps, radii and height)"),
                 ("viewporttool", "src/editor/ViewportTool.cpp (`ReleaseTransformGizmo` is new)")]
lines.append("## The review and fix pass's statement-deletion sweep\n")
lines.append("`run-sweeps-review.sh` (S22b's `sweep.py`, a snapshot of the pass's code tip): only what the pass changed or added, because the rest of both files was swept by the first and second looks above.\n")
lines.append("| File | statements | killed | survived | not mutants |\n|---|---|---|---|---|")
for label, title in review_sweeps:
    c = counts(os.path.join(sweep_dir, "sweep-review", label + ".tsv"))
    if c is not None:
        lines.append("| %s | %d | %d | %d | %d |" % (title, c[0], c[1], c[2], c[3]))
lines.append("")
after = counts(os.path.join(sweep_dir, "sweep-review", "edit-after-case.tsv"))
if after is not None:
    lines.append("`ColliderEdit.cpp` again after the overflow case was added (`795b680`; the same ranges, `sweep-review/edit-after-case.tsv`): %d statements, %d killed, %d survived, %d not mutants. "
                 "The five `std::isfinite` survivors below are killed; the two that remain are the null checks, argued below.\n" % after)
survivors = []
for label, title in review_sweeps:
    path = os.path.join(sweep_dir, "sweep-review", label + ".tsv")
    if os.path.exists(path):
        for row in open(path):
            cols = row.rstrip("\n").split("\t")
            if len(cols) > 2 and cols[1] == "SURVIVED":
                survivors.append("%s %s: `%s`" % (label, cols[0], cols[3].strip()[:110].replace("`", "'") if len(cols) > 3 else ""))
if survivors:
    lines.append("**Survivors of the pass's sweep, each read in the code** (the reason is in REVIEW_SURVIVORS of `gen_readme.py`):\n")
    for item in survivors:
        lines.append("- " + item)
    lines.append("")
    for reason in REVIEW_SURVIVORS:
        lines.append("- " + reason)
    lines.append("")
open(out_path, "w").write("\n".join(lines) + "\n")
