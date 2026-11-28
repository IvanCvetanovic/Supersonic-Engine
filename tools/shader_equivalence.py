#!/usr/bin/env python3
"""Does a scratch compiler's shader build draw the picture the committed blobs draw? (F3, step 8)

    tools/shader-equivalence.sh --exe <SupersonicEngine> [--only AllPasses,MainScene | --all] [--compiler PATH]
                                [--base-ref REV] [--control] [--work DIR] [--keep]

The cloud has no pinned glslc, so C* items that edit GLSL iterate on blobs made by whatever compiler is there (a distro
glslc, or tools/glslc_shim.py over libshaderc). Their BYTES are not the committed bytes, even for unchanged GLSL; what
earns them trust is the PICTURE. This renders each fixture four times with the engine's own capture path, as a packaged
game (tools/fixtures.py): twice with the committed blobs and twice with scratch blobs made from the same sources
(`tools/shaders.sh scratch`), and says for each:

    IDENTICAL   the two pictures are byte for byte equal
    NEAR        they differ in at most 0.5 percent of their pixels, by at most 1/255 in any channel. Both numbers are
                guesses; they are printed with every row and the first run's belong in the handoff (F3's open question).
                The tolerance exists because two equivalent SPIR-V modules can lower to different lavapipe code and
                differ in the last bit; it is never a reason to widen a gate that a game's goldens use.
    DIFFERENT   anything more

and REPEATABLE (the two renders of one side are equal) or NOT REPEATABLE (the device is not an oracle: nothing below means
anything). Exit 0 when every row is IDENTICAL or NEAR and every side repeats, 1 otherwise, 2 for a usage error.

--control builds scratch blobs from a shader.frag with its output channels swapped and renders the two references: each
must read DIFFERENT, or this script cannot see a difference and says so. A check that cannot fail proves nothing.

--base-ref REV is the DIFFERENTIAL, for when the baseline above reads DIFFERENT (the scratch compiler is too far from the
pin): the committed side is replaced by a scratch build of REV's GLSL made by the SAME compiler, so the compiler cancels and
a difference is attributable to the GLSL change. Its pictures are evidence about that change only and are never compared
with the pinned build's, whose final judgement is the owner's PC's.

Needs a Vulkan device and somewhere to open a window (`xvfb-run -a`, which tools/shader-equivalence.sh adds). Stdlib only,
Python 3.8 or newer.
"""

import argparse
import hashlib
import os
import shutil
import stat
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fixtures  # noqa: E402  (tools/fixtures.py: the engine launcher and the picture diff)

ROOT = fixtures.ROOT
NEAR_PIXEL_PERCENT = 0.5
NEAR_CHANNEL_DELTA = 1
DEFAULT_FIXTURES = "AllPasses,MainScene"


def md5(data):
    return hashlib.md5(data).hexdigest()


def classify(png_a, png_b):
    """(word, the fixtures.Diff, percent of pixels that differ)."""
    if png_a == png_b:
        return "IDENTICAL", None, 0.0
    diff = fixtures.diff_pictures(png_a, png_b)
    if diff.size_differs:
        return "DIFFERENT", diff, 100.0
    percent = 100.0 * diff.pixels / max(diff.total, 1)
    if diff.pixels == 0:
        return "IDENTICAL", diff, 0.0
    if percent <= NEAR_PIXEL_PERCENT and diff.max_delta <= NEAR_CHANNEL_DELTA:
        return "NEAR", diff, percent
    return "DIFFERENT", diff, percent


def describe(diff, percent):
    if diff is None:
        return "0 pixels differ"
    if diff.size_differs:
        return "sizes differ: %s against %s" % (diff.size_a, diff.size_b)
    return "%d of %d pixels differ (%.4f percent), largest channel difference %d/255" % (
        diff.pixels, diff.total, percent, diff.max_delta)


def make_compiler(work, explicit):
    """A glslc-shaped executable: the one asked for, a glslc on PATH, or the shim over libshaderc."""
    if explicit:
        return os.path.abspath(explicit), "the compiler asked for"
    found = shutil.which("glslc")
    if found:
        return found, "glslc on PATH"
    wrapper_dir = os.path.join(work, "bin")
    os.makedirs(wrapper_dir, exist_ok=True)
    wrapper = os.path.join(wrapper_dir, "glslc")
    with open(wrapper, "w", encoding="utf-8") as handle:
        handle.write('#!/bin/sh\nexec "%s" -I "%s" "$@"\n' % (sys.executable, os.path.join(HERE, "glslc_shim.py")))
    os.chmod(wrapper, os.stat(wrapper).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return wrapper, "tools/glslc_shim.py over libshaderc"


def scratch(tree, out, compiler):
    """`tools/shaders.sh scratch` of `tree` into `out`."""
    command = ["bash", os.path.join(HERE, "shaders.sh"), "scratch", "--engine", tree, "--out", out,
               "--compiler", compiler]
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log = done.stdout.decode("utf-8", errors="replace")
    if done.returncode != 0:
        raise fixtures.ToolError("scratch compile failed (exit %d):\n%s" % (done.returncode, log[-3000:]))
    return log


def tree_with_other_assets(tree):
    """<tree>/assets/<everything but shaders> as links into the repository's, so a run folder made from it has them."""
    assets = os.path.join(ROOT, "assets")
    os.makedirs(os.path.join(tree, "assets"), exist_ok=True)
    for name in os.listdir(assets):
        if name == "shaders":
            continue
        link = os.path.join(tree, "assets", name)
        if not os.path.lexists(link):
            os.symlink(os.path.join(assets, name), link)


def copy_shader_inputs(source_dir, tree):
    destination = os.path.join(tree, "assets", "shaders")
    os.makedirs(destination, exist_ok=True)
    for name in os.listdir(source_dir):
        path = os.path.join(source_dir, name)
        if os.path.isfile(path):
            shutil.copy2(path, destination)
    os.makedirs(os.path.join(tree, "cmake"), exist_ok=True)
    shutil.copy2(os.path.join(ROOT, "cmake", "ShaderJobs.cmake"), os.path.join(tree, "cmake"))


def control_tree(work):
    """A copy of the shader inputs whose shader.frag has its colour channels swapped on the lit surface."""
    tree = os.path.join(work, "control-tree")
    copy_shader_inputs(os.path.join(ROOT, "assets", "shaders"), tree)
    tree_with_other_assets(tree)
    path = os.path.join(tree, "assets", "shaders", "shader.frag")
    with open(path, "r", encoding="utf-8", newline="") as handle:
        text = handle.read()
    needle = "outColor = vec4(color, albedoTex.a * instances[fragInstance].albedoColor.a);"
    if text.count(needle) != 1:
        raise fixtures.ToolError("shader.frag has no single line '%s': the control edit needs updating" % needle)
    with open(path, "w", encoding="utf-8", newline="") as handle:
        handle.write(text.replace(needle, needle.replace("vec4(color,", "vec4(color.bgr,")))
    return tree


def base_tree(work, ref):
    """The shader inputs of git revision `ref`, with the repository's other assets linked in."""
    tree = os.path.join(work, "base-tree")
    os.makedirs(tree, exist_ok=True)
    archive = subprocess.run(["git", "-C", ROOT, "archive", ref, "assets/shaders"], stdout=subprocess.PIPE)
    if archive.returncode != 0:
        raise fixtures.ToolError("git archive %s assets/shaders failed" % ref)
    untar = subprocess.run(["tar", "-x", "-C", tree], input=archive.stdout)
    if untar.returncode != 0:
        raise fixtures.ToolError("could not unpack %s" % ref)
    shaders = os.path.join(tree, "assets", "shaders")
    for name in ("compiler.pin", "shaders.lock"):
        if not os.path.exists(os.path.join(shaders, name)):
            shutil.copy2(os.path.join(ROOT, "assets", "shaders", name), shaders)
    os.makedirs(os.path.join(tree, "cmake"), exist_ok=True)
    table = subprocess.run(["git", "-C", ROOT, "show", "%s:cmake/ShaderJobs.cmake" % ref], stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL)
    if table.returncode == 0:
        with open(os.path.join(tree, "cmake", "ShaderJobs.cmake"), "wb") as handle:
            handle.write(table.stdout)
    else:
        shutil.copy2(os.path.join(ROOT, "cmake", "ShaderJobs.cmake"), os.path.join(tree, "cmake"))
    tree_with_other_assets(tree)
    return tree


def link_repository_folders(run_dir):
    """The fixtures' scenes, textures and environment maps live under tests/, not assets/: a run folder needs them too.

    Without this the engine says "No scene file at ..." and draws its built-in scene, exits 0 and writes a picture, and
    every fixture outside assets/scenes then differs from the committed side by the whole picture.
    """
    link = os.path.join(run_dir, "tests")
    if not os.path.lexists(link):
        os.symlink(os.path.join(ROOT, "tests"), link)


def render(engine, entry, work, label, cwd):
    png = os.path.join(work, "%s.%s.png" % (entry["name"], label))
    run = fixtures.run_engine(engine, entry, png, cwd=cwd)
    fixtures.require_ran(run)
    if "No scene file at" in run.log:
        raise fixtures.ToolError("%s: the engine found no scene file and drew its built-in scene instead (run folder %s): "
                                 "a picture of that proves nothing" % (entry["name"], cwd))
    return run.png_bytes()


def main(argv):
    parser = argparse.ArgumentParser(description="scratch blobs against committed blobs, by picture")
    parser.add_argument("--exe", help="the engine binary (default: build/SupersonicEngine and its neighbours)")
    parser.add_argument("--only", help="comma-separated fixture names (default: %s)" % DEFAULT_FIXTURES)
    parser.add_argument("--all", action="store_true", help="every fixture in tests/fixtures/fixtures.json")
    parser.add_argument("--compiler", help="the scratch compiler (default: glslc on PATH, else tools/glslc_shim.py)")
    parser.add_argument("--base-ref", help="the differential: compare a scratch build of this revision's GLSL instead")
    parser.add_argument("--control", action="store_true", help="also prove a deliberate edit reads DIFFERENT")
    parser.add_argument("--work", help="where to put the run folders and pictures (default: a temp folder, removed)")
    parser.add_argument("--keep", action="store_true", help="keep the work folder")
    parser.add_argument("--png-dir", help="keep each picture here")
    args = parser.parse_args(argv)

    try:
        entries = fixtures.select(fixtures.load_catalogue(), None if args.all else (args.only or DEFAULT_FIXTURES))
        work = args.work or tempfile.mkdtemp(prefix="supersonic-equivalence-")
        os.makedirs(work, exist_ok=True)
        keep = args.keep or bool(args.work)
        try:
            return run(args, entries, work)
        finally:
            if not keep:
                shutil.rmtree(work, ignore_errors=True)
    except fixtures.ToolError as error:
        print("shader-equivalence: %s" % error, file=sys.stderr)
        return 1


def run(args, entries, work):
    engine = fixtures.Engine(fixtures.find_engine(args.exe), work, "equivalence")
    compiler, compiler_note = make_compiler(work, args.compiler)
    print("scratch compiler: %s (%s)" % (compiler, compiler_note))

    scratch_dir = os.path.join(work, "scratch-run")
    scratch(ROOT, scratch_dir, compiler)
    link_repository_folders(scratch_dir)
    if args.base_ref:
        reference_dir = os.path.join(work, "base-scratch-run")
        scratch(base_tree(work, args.base_ref), reference_dir, compiler)
        link_repository_folders(reference_dir)
        reference_label = "scratch build of %s's GLSL" % args.base_ref
        reference_cwd = reference_dir
        print("DIFFERENTIAL: the reference side is a %s, made by the same compiler; nothing below is comparable with "
              "the pinned build's pictures." % reference_label)
    else:
        reference_label = "committed blobs"
        reference_cwd = ROOT

    keep_pictures = args.png_dir
    if keep_pictures:
        os.makedirs(keep_pictures, exist_ok=True)

    failures = 0
    rows = []
    references = {}
    print("\n%-24s %-10s %-9s %s" % ("fixture", "class", "repeats", "detail (scratch against the %s)" % reference_label))
    for entry in entries:
        ref1 = render(engine, entry, work, "ref1", reference_cwd)
        ref2 = render(engine, entry, work, "ref2", reference_cwd)
        new1 = render(engine, entry, work, "scratch1", scratch_dir)
        new2 = render(engine, entry, work, "scratch2", scratch_dir)
        references[entry["name"]] = ref1
        repeats = ref1 == ref2 and new1 == new2
        word, diff, percent = classify(new1, ref1)
        ok = repeats and word in ("IDENTICAL", "NEAR")
        failures += 0 if ok else 1
        rows.append((entry["name"], word, repeats))
        print("%-24s %-10s %-9s %s" % (entry["name"], word, "yes" if repeats else "NO",
                                       describe(diff, percent)))
        print("%-24s %-10s %-9s reference md5 %s, scratch md5 %s" % ("", "", "", md5(ref1), md5(new1)))
        if not repeats:
            print("%-24s NOT REPEATABLE: %s%s render differs from itself; this device is not an oracle for this scene"
                  % ("", "the reference " if ref1 != ref2 else "", "scratch " if new1 != new2 else ""))
        if keep_pictures:
            for label, data in (("reference", ref1), ("scratch", new1)):
                with open(os.path.join(keep_pictures, "%s.%s.png" % (entry["name"], label)), "wb") as handle:
                    handle.write(data)

    good = sum(1 for _, word, repeats in rows if repeats and word in ("IDENTICAL", "NEAR"))
    print("\n%d of %d fixtures IDENTICAL or NEAR (NEAR: at most %.1f percent of pixels, at most %d/255 in a channel; "
          "guesses)" % (good, len(rows), NEAR_PIXEL_PERCENT, NEAR_CHANNEL_DELTA))
    if any(word == "DIFFERENT" for _, word, _ in rows) and not args.base_ref:
        print("BASELINE DIFFERENT: the scratch compiler's blobs of UNCHANGED sources do not draw the committed picture even "
              "within the tolerance, so a scratch picture cannot be compared with a committed one. The route is not "
              "abandoned, it is demoted: rerun with --base-ref <the commit the GLSL edit started from> to compare two "
              "scratch builds by the same compiler.")

    if args.control:
        control_dir = os.path.join(work, "control-scratch-run")
        scratch(control_tree(work), control_dir, compiler)
        link_repository_folders(control_dir)
        controls = [e for e in entries if e["name"] in ("AllPasses", "MainScene")] or entries[:2]
        seen = 0
        for entry in controls:
            picture = render(engine, entry, work, "control", control_dir)
            word, diff, percent = classify(picture, references[entry["name"]])
            print("control %-16s %-10s %s" % (entry["name"], word, describe(diff, percent)))
            if word == "DIFFERENT":
                seen += 1
        if seen == 0:
            print("CONTROL FAILED: a shader.frag with its colour channels swapped read IDENTICAL or NEAR on every "
                  "fixture: this script cannot see a difference, so its other results mean nothing.")
            failures += 1
        else:
            print("control: the deliberate edit reads DIFFERENT on %d of %d fixtures, as it must" % (seen, len(controls)))

    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
