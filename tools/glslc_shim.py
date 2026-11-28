#!/usr/bin/env python3
"""A glslc-shaped command over libshaderc, for a machine that has no glslc: the cloud's scratch compiler.

    glslc_shim.py --version
    glslc_shim.py [-DNAME[=VALUE]]... [-I DIR]... <source.vert|.frag|.comp> -o <output.spv>

It is the fallback of tools/shader-equivalence.sh (F3, step 8): the cloud box has libshaderc.so.1 (2023.8) and no glslc,
the apt package is not installed there (a glslc on the system PATH would be found by every CMake configure on the box,
and it is not the pin), and the bytes it makes are NOT the committed bytes: `--version` says what it is, and
tools/ShaderTool.cmake never mistakes it for the pin. What it is for is running the engine on shaders made from GLSL
the owner's PC has not compiled yet, and a picture is how those are compared, never the bytes.

`#include "x"` lines are expanded here, textually, the way glslc's include handler would find the file (beside the
including file, then each -I folder), so no include callback has to cross ctypes. The shader stage comes from the
extension. Vulkan 1.0, as glslc defaults; no optimisation request (libshaderc's default).

Python 3.8 or newer, the standard library only. SHADERC_LIBRARY names another library than libshaderc.so.1.
"""

import ctypes
import os
import re
import sys

LIBRARY = os.environ.get("SHADERC_LIBRARY", "libshaderc.so.1")

# shaderc.h: shaderc_vertex_shader, shaderc_fragment_shader, shaderc_compute_shader.
KINDS = {".vert": 0, ".frag": 1, ".comp": 2}
TARGET_ENV_VULKAN = 0
ENV_VERSION_VULKAN_1_0 = 1 << 22
STATUS_SUCCESS = 0

INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"\n]+)"[^\n]*$')


def load():
    lib = ctypes.CDLL(LIBRARY)
    c_void_p, c_char_p, c_size_t, c_int = ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_int
    lib.shaderc_compiler_initialize.restype = c_void_p
    lib.shaderc_compiler_release.argtypes = [c_void_p]
    lib.shaderc_compile_options_initialize.restype = c_void_p
    lib.shaderc_compile_options_release.argtypes = [c_void_p]
    lib.shaderc_compile_options_add_macro_definition.argtypes = [c_void_p, c_char_p, c_size_t, c_char_p, c_size_t]
    lib.shaderc_compile_options_set_target_env.argtypes = [c_void_p, c_int, ctypes.c_uint32]
    lib.shaderc_compile_into_spv.argtypes = [c_void_p, c_char_p, c_size_t, c_int, c_char_p, c_char_p, c_void_p]
    lib.shaderc_compile_into_spv.restype = c_void_p
    lib.shaderc_result_get_compilation_status.argtypes = [c_void_p]
    lib.shaderc_result_get_compilation_status.restype = c_int
    lib.shaderc_result_get_error_message.argtypes = [c_void_p]
    lib.shaderc_result_get_error_message.restype = c_char_p
    lib.shaderc_result_get_length.argtypes = [c_void_p]
    lib.shaderc_result_get_length.restype = c_size_t
    lib.shaderc_result_get_bytes.argtypes = [c_void_p]
    lib.shaderc_result_get_bytes.restype = c_void_p
    lib.shaderc_result_release.argtypes = [c_void_p]
    return lib


def expand(path, include_dirs, depth=0):
    """The text of `path` with every #include "x" line replaced by the file it names."""
    if depth > 16:
        raise SystemExit("%s: includes nested too deep" % path)
    with open(path, "r", encoding="utf-8", newline="") as handle:
        text = handle.read().replace("\r\n", "\n")
    out = []
    for line in text.split("\n"):
        match = INCLUDE.match(line)
        if not match:
            out.append(line)
            continue
        name = match.group(1)
        found = None
        for folder in [os.path.dirname(path) or "."] + include_dirs:
            candidate = os.path.join(folder, name)
            if os.path.isfile(candidate):
                found = candidate
                break
        if found is None:
            raise SystemExit('%s: error: cannot find include "%s"' % (path, name))
        out.append(expand(found, include_dirs, depth + 1))
    return "\n".join(out)


def main(argv):
    if "--version" in argv:
        # Never the pin: tools/ShaderTool.cmake reads the first line and compares it with `shaderc <pin>`.
        print("glslc_shim (libshaderc.so.1 through ctypes; NOT glslc, NOT the pin)")
        print("library %s" % LIBRARY)
        return 0

    defines, include_dirs, source, output = [], [], None, None
    i = 0
    while i < len(argv):
        arg = argv[i]
        if arg == "-o" and i + 1 < len(argv):
            output = argv[i + 1]
            i += 1
        elif arg.startswith("-D"):
            defines.append(arg[2:])
        elif arg == "-I" and i + 1 < len(argv):
            include_dirs.append(argv[i + 1])
            i += 1
        elif arg.startswith("-I"):
            include_dirs.append(arg[2:])
        elif arg.startswith("-"):
            sys.stderr.write("glslc_shim: unsupported option %s\n" % arg)
            return 2
        else:
            source = arg
        i += 1
    if not source or not output:
        sys.stderr.write("glslc_shim: needs a source and -o <output>\n")
        return 2
    kind = KINDS.get(os.path.splitext(source)[1])
    if kind is None:
        sys.stderr.write("glslc_shim: cannot tell the shader stage of %s from its extension\n" % source)
        return 2

    text = expand(source, include_dirs).encode("utf-8")
    lib = load()
    compiler = lib.shaderc_compiler_initialize()
    options = lib.shaderc_compile_options_initialize()
    try:
        for define in defines:
            name, _, value = define.partition("=")
            lib.shaderc_compile_options_add_macro_definition(options, name.encode(), len(name.encode()),
                                                             value.encode(), len(value.encode()))
        lib.shaderc_compile_options_set_target_env(options, TARGET_ENV_VULKAN, ENV_VERSION_VULKAN_1_0)
        result = lib.shaderc_compile_into_spv(compiler, text, len(text), kind, source.encode(), b"main", options)
        try:
            if lib.shaderc_result_get_compilation_status(result) != STATUS_SUCCESS:
                message = lib.shaderc_result_get_error_message(result) or b""
                sys.stderr.write(message.decode("utf-8", errors="replace"))
                return 1
            length = lib.shaderc_result_get_length(result)
            data = ctypes.string_at(lib.shaderc_result_get_bytes(result), length)
        finally:
            lib.shaderc_result_release(result)
    finally:
        lib.shaderc_compile_options_release(options)
        lib.shaderc_compiler_release(compiler)
    with open(output, "wb") as handle:
        handle.write(data)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
