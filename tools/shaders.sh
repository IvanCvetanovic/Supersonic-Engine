#!/usr/bin/env bash
#
# tools/shaders.sh <command> [options]   - sugar over tools/ShaderTool.cmake, for Linux, macOS and Git Bash.
#
#   jobs | digests | status | plan | verify | build | lock | scratch | consistency
#
#   --strict            status: excuse nothing (the merge gate; what a game runs before it bumps its engine pin)
#   --base <ref>        plan: the commit the shader batch started from
#   --handoff <file>    plan: compare the lists with that handoff's instead of just printing them
#   --all               build: compile every job
#   --only <outputs>    build, scratch: only these (space or comma separated)
#   --out <dir>         scratch: the run folder
#   --compiler <path>   the glslc to use (default: PATH, then $VULKAN_SDK/bin)
#   --any-compiler      verify: a compiler that is not the pin is allowed, and said so (a look, never a proof)
#   --engine <dir>      look at another checkout
#
# The tool is a cmake -P script and a cmake -P script can only exit 0 or 1, so it ends every run with
# `shadertool-exit: <code> <word>`; this turns that into the exit status: 0 ok, 1 stale or different, 2 blob drift,
# 3 usage or an environment that cannot answer. Documentation: the top of tools/ShaderTool.cmake, and AGENTS.md "Shaders".
set -u

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if command -v cygpath >/dev/null 2>&1; then
    root="$(cygpath -m "$root")"            # Git Bash: the native cmake wants C:/..., not /c/...
fi

command_name="${1:-}"
if [ -z "$command_name" ] || [ "$command_name" = "-h" ] || [ "$command_name" = "--help" ]; then
    sed -n '3,/^set -u/p' "${BASH_SOURCE[0]}" | sed -e '$d' -e 's/^# \{0,1\}//'
    exit 3
fi
shift

args=("-DSHADER_CMD=${command_name}")
while [ $# -gt 0 ]; do
    case "$1" in
        --strict)       args+=("-DSHADER_STRICT=ON") ;;
        --all)          args+=("-DSHADER_ALL=ON") ;;
        --any-compiler) args+=("-DSHADER_ANY_COMPILER=ON") ;;
        --base)         args+=("-DSHADER_BASE=${2:?--base needs a ref}"); shift ;;
        --handoff)      args+=("-DSHADER_HANDOFF=${2:?--handoff needs a file}"); shift ;;
        --only)         args+=("-DSHADER_ONLY=${2:?--only needs outputs}"); shift ;;
        --out)          args+=("-DSHADER_OUT=${2:?--out needs a folder}"); shift ;;
        --compiler)     args+=("-DSHADER_COMPILER=${2:?--compiler needs a path}"); shift ;;
        --engine)       args+=("-DSHADER_ENGINE_DIR=${2:?--engine needs a folder}"); shift ;;
        *) echo "shaders.sh: unknown option $1 (see the top of this file)" >&2; exit 3 ;;
    esac
    shift
done

cmake_bin="${CMAKE:-cmake}"
if ! command -v "$cmake_bin" >/dev/null 2>&1; then
    echo "shaders.sh: no cmake on PATH (set CMAKE=<path> to name one)" >&2
    exit 3
fi

err="$(mktemp)"
trap 'rm -f "$err"' EXIT
# stdout is the tool's machine-readable output (jobs, digests, plan) and passes straight through.
"$cmake_bin" "${args[@]}" -P "${root}/tools/ShaderTool.cmake" 2>"$err"
rc=$?
# Everything a person reads is on stderr. CMake's own "CMake Error ... Call Stack" block after a failure repeats the exit
# line and is dropped.
awk '/^CMake Error at .*ShaderTool\.cmake/ {skip=1} !skip {print}' "$err" >&2
code="$(sed -n 's/^shadertool-exit: \([0-9][0-9]*\) .*/\1/p' "$err" | tail -n 1)"
if [ -z "$code" ]; then
    echo "shaders.sh: the tool ended without its exit line (cmake status $rc); something is wrong with the tool or with cmake itself" >&2
    exit 3
fi
exit "$code"
