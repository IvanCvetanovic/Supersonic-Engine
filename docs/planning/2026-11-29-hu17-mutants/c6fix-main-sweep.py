#!/usr/bin/env python3
"""A statement-deletion sweep of SupersonicHeadless's main() (src/headless_main.cpp), with the EXIT TABLE as the judge (HU17, C6's fix pass).

c6-sweep.py judges a removed statement by the suites, and no suite runs a main(): the C6 review found that the sweep's "every function this stage creates" left this one out.
Here every single-line statement of main() is removed in turn (replaced by a comment), the file is compiled on its own against the tree's libSupersonicCore.a (the library is
the same in every mutant, which is why this needs no worktree), the result stands in a copy of the tree's layout, and c6-exit-table.sh runs over it. One line per statement:
BUILD-FAIL (does not compile without it), CAUGHT with the rows that failed, or NOT CAUGHT. The scratch folder is removed at the end; the working tree is never edited.

usage: c6fix-main-sweep.py <build tree> <out file>          (run from the repository root; the tree is built, with tests/headless_probe_host and libSupersonicCore.a)
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
INC = ["src", "third_party/glm", "third_party/entt-3.13.2/src", "third_party/imgui", "third_party/stb", "third_party/tinygltf"]
DEFS = ["-DGLFW_INCLUDE_NONE", "-DGLM_ENABLE_EXPERIMENTAL", "-DGLM_FORCE_DEPTH_ZERO_TO_ONE", "-DGLM_FORCE_RADIANS", "-DSUPERSONIC_AUDIO_ALSA=1", "-DSUPERSONIC_PLATFORM_LINUX=1"]


def main():
    tree = Path(sys.argv[1]).resolve()
    out_path = Path(sys.argv[2])
    source = (ROOT / "src/headless_main.cpp").read_text().split("\n")
    begin = next(i for i, l in enumerate(source) if l.startswith("int main("))
    end = next(i for i in range(begin, len(source)) if source[i] == "}")
    statements = [i for i in range(begin + 1, end) if re.search(r"[;}]\s*$", source[i]) and source[i].strip() not in ("}", "") and not source[i].strip().startswith("//")]
    scratch = Path(tempfile.mkdtemp(prefix="c6fix-main-sweep."))
    rows = []
    try:
        (scratch / "tests").mkdir()
        (scratch / "tests/headless_probe_host").symlink_to(tree / "tests/headless_probe_host")
        link = [str(tree / "libSupersonicCore.a"), "/usr/lib/x86_64-linux-gnu/libvulkan.so", str(tree / "third_party/glfw-3.4/src/libglfw3.a"), "/usr/lib/x86_64-linux-gnu/librt.a", "-lm", "-ldl",
                "/usr/lib/x86_64-linux-gnu/libasound.so"]
        for number, line in [(None, None)] + [(i, source[i]) for i in statements]:
            text = list(source)
            label = "CONTROL (the file as it is)" if number is None else f"{number + 1}: {line.strip()}"
            if number is not None:
                text[number] = "    /* removed: " + line.strip().replace("*/", "* /") + " */"
            (scratch / "m.cpp").write_text("\n".join(text))
            cmd = ["c++", *DEFS, *[f"-I{ROOT / d}" for d in INC], "-O1", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wl,--as-needed", str(scratch / "m.cpp"), "-o", str(scratch / "SupersonicHeadless"), *link]
            built = subprocess.run(cmd, capture_output=True, text=True)
            if built.returncode != 0:
                rows.append(f"BUILD-FAIL  {label}")
                continue
            ran = subprocess.run([str(ROOT / "docs/planning/2026-11-29-hu17-mutants/c6-exit-table.sh"), str(scratch)], cwd=str(ROOT), capture_output=True, text=True)
            failed = [l[6:].split(":")[0] for l in ran.stdout.split("\n") if l.startswith("FAIL")]
            if number is None:
                rows.append(("CONTROL ok: every row held" if ran.returncode == 0 else "CONTROL BROKEN: " + "; ".join(failed)) + "  " + label)
            else:
                rows.append((f"CAUGHT       {label}   by {len(failed)} row(s): " + "; ".join(failed)) if failed else f"NOT CAUGHT   {label}")
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    out_path.write_text("\n".join(rows) + "\n")
    print("\n".join(rows))
    bad = [r for r in rows if r.startswith("NOT CAUGHT") or r.startswith("CONTROL BROKEN")]
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
