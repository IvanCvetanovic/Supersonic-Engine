#!/usr/bin/env python3
"""Writes README.md from mutants.py, the mutation results and the sweep results.

usage: gen_readme.py <results-first-pass.tsv> <results-final.tsv> <sweep dir holding *.tsv> <out README.md>
"""
import os
import sys

first_path, final_path, sweep_dir, out_path = sys.argv[1:5]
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
EQUIVALENT = {
    "E65": "equivalent: EnTT 3.13 answers `all_of` for a null or a destroyed entity with false, so the guard is belt and braces (as S22a found for `registry.valid()` in `ContactPoint`); it stays",
    "R16": "equivalent: with the guard gone a zero-volume matrix inverts to infinities and NaN, which fall out of `IntersectRayAABB`'s and the distance's comparisons, so the entity is still not picked; the guard (the first pass's own, moved) stays as the cheap way to say it",
}
NO_SUITE = {"L05", "L06"}
lines = []
lines.append("# S22b mutants\n")
lines.append("Each `.patch` here is one deliberate defect in `src/`, made against the code of card S22b (`git apply` them at the root of a scratch worktree of the tip the card's \"As built (running)\" names), so that "
             "the owner can replay what the card says caught it, or did not. A gate that cannot fail proves nothing, and a mutant that no gate catches is a finding. "
             "%d were made, one at a time (`mutants.py` is the specification: the file, the text replaced, what replaces it, the suites it is held against), and a second kind of check "
             "follows the table: every statement of the functions the card created was deleted in turn.\n" % len(spec))
lines.append("Replay one in a scratch worktree, never in the working tree (the runner refuses any folder that is not `/tmp/...mut...`):\n")
lines.append("```bash\ngit worktree add --detach /tmp/w1-mut-s22b <the tip>\ncd <the tip's checkout>/docs/planning/2026-12-06-s22b-mutants\n"
             "python3 mutate_fast.py /tmp/w1-mut-s22b mutants.py /tmp/s22b-out E11 E21     # ids; none runs all\n"
             "git -C /tmp/w1-mut-s22b worktree remove --force /tmp/w1-mut-s22b\n```\n")
lines.append("`mutate_fast.py` compiles ONE translation unit at -O0 and links it, first, ahead of `libSupersonicCore.a` of a Release build of the same tree (`MUT_LIB`, `MUT_GLFW`), "
             "with the suites' own objects, and runs each named suite from the worktree's root: seconds a mutant, where a rebuild is minutes. Its first act is a CONTROL: the unmutated unit must pass "
             "every suite it is held against, or the run says so and stops. `results-first-pass.tsv` is the first run (against `c73901f`); `results-final.tsv` is the rerun of every one that was not caught, "
             "after the cases below were added. The paths in the scripts are the cloud box's.\n")
lines.append("## The mutants\n")
lines.append("Ids: G `ColliderGeometry`, E `ColliderEdit`, R `Raycast`, Z `ColliderGizmo`, L `EditorLayer` and `InspectorPanel`.\n")
lines.append("| Id | Defect | First pass | Final | Held by |\n|---|---|---|---|---|")
for mid, m in spec.items():
    f = first.get(mid, ["", "", "(added after the first pass)", ""])
    g = final.get(mid, f)
    held = g[3].replace("|", "/")[:150]
    verdict_first = f[2]
    verdict_final = g[2]
    if mid in EQUIVALENT and verdict_final != "CAUGHT":
        verdict_final = "EQUIVALENT"
        held = EQUIVALENT[mid]
    if mid in NO_SUITE and verdict_final != "CAUGHT":
        verdict_final = "NOT CAUGHT (no suite runs it)"
        held = "held by the editor checklist of the handoff, by a person, and by nothing in the cloud"
    lines.append("| %s | %s | %s | %s | %s |" % (mid, m["name"].replace("-", " "), verdict_first, verdict_final, held))
lines.append("")
lines.append("## The statement-deletion sweep\n")
for name in sorted(os.listdir(sweep_dir)):
    if not name.endswith(".tsv"):
        continue
    rows = [l.rstrip("\n").split("\t") for l in open(os.path.join(sweep_dir, name))]
    killed = sum(1 for r in rows if r[1] == "KILLED")
    survived = [r for r in rows if r[1] == "SURVIVED"]
    nofit = sum(1 for r in rows if r[1].startswith("NOFIT"))
    lines.append("### %s: %d statements, %d killed, %d survived, %d not mutants (they did not compile or link)\n" % (name[:-4], len(rows), killed, len(survived), nofit))
    if survived:
        lines.append("Survivors (lines of the file the sweep was run against, and the statement):\n")
        for r in survived:
            lines.append("- `%s`: `%s`" % (r[0], r[4][:130] if len(r) > 4 else ""))
        lines.append("")
open(out_path, "w").write("\n".join(lines) + "\n")
