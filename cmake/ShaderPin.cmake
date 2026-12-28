# The shader compiler's pin, and the guard that keeps a compiler that is not the pin from writing into the source tree.
#
# Shared by CMakeLists.txt (the Shaders target) and tools/ShaderTool.cmake, so there is one reading of the pin file, one
# way to ask a compiler what it is and one rule for what counts as the pin. Plain functions, no state, nothing that
# needs a project: both a configure and a `cmake -P` script include it.
#
# assets/shaders/compiler.pin is two lines, edited by hand and only by an explicit decision of the owner, in a commit that
# rebuilds every blob:
#
#     sdk 1.4.357.0          the Vulkan SDK whose glslc made the committed blobs (CI installs exactly this)
#     shaderc v2026.3        what that glslc calls itself: the start of the first line of `glslc --version`
#
# A compiler is the pin when the first line of its --version output, with any CR removed, is `shaderc v2026.3` and then
# either ends or goes on after a space. A string prefix alone would take v2026.30 for v2026.3.

# supersonic_shader_read_text(<path> <out>): the file's text with CRLF turned into LF. A Windows checkout with
# core.autocrlf=true has CRLF in everything git calls text, and everything this reads is parsed line by line.
# file(READ) already does this in the CMake versions tried (3.20.5, 3.28.3, 4.3.1; so does the output of execute_process),
# which is why no test can tell this REPLACE from its absence. It stays for a CMake that does not: a CR that got through would
# make every digest of a CRLF checkout differ from the lock a LF checkout wrote.
function(supersonic_shader_read_text path outVar)
    file(READ "${path}" _text)
    string(REPLACE "\r\n" "\n" _text "${_text}")
    set(${outVar} "${_text}" PARENT_SCOPE)
endfunction()

# supersonic_shader_pin_read(<pin file> <sdk var> <shaderc var> <ok var>): ok is TRUE when both lines were found.
function(supersonic_shader_pin_read pinFile sdkVar shadercVar okVar)
    set(${sdkVar} "" PARENT_SCOPE)
    set(${shadercVar} "" PARENT_SCOPE)
    set(${okVar} FALSE PARENT_SCOPE)
    if (NOT EXISTS "${pinFile}")
        return()
    endif()
    supersonic_shader_read_text("${pinFile}" _text)
    set(_sdk "")
    set(_shaderc "")
    if ("${_text}" MATCHES "(^|\n)sdk[ \t]+([^ \t\n]+)")
        set(_sdk "${CMAKE_MATCH_2}")
    endif()
    if ("${_text}" MATCHES "(^|\n)shaderc[ \t]+([^ \t\n]+)")
        set(_shaderc "${CMAKE_MATCH_2}")
    endif()
    if (_sdk AND _shaderc)
        set(${sdkVar} "${_sdk}" PARENT_SCOPE)
        set(${shadercVar} "${_shaderc}" PARENT_SCOPE)
        set(${okVar} TRUE PARENT_SCOPE)
    endif()
endfunction()

# supersonic_shader_compiler_version(<compiler> <first line var> <full text var> <ok var>): runs `<compiler> --version`.
# The first line is what the pin is compared with; the full text goes into the lock's header. A compiler that does not
# answer is not ok, and a stub that prints something and fails (a launcher with no JDK behind it is the usual story)
# is not ok either.
function(supersonic_shader_compiler_version compiler firstVar fullVar okVar)
    set(${firstVar} "" PARENT_SCOPE)
    set(${fullVar} "" PARENT_SCOPE)
    set(${okVar} FALSE PARENT_SCOPE)
    if (NOT compiler)
        return()
    endif()
    execute_process(COMMAND "${compiler}" --version
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    if (NOT _rc EQUAL 0)
        return()
    endif()
    set(_text "${_out}${_err}")
    string(REPLACE "\r\n" "\n" _text "${_text}")
    string(REGEX REPLACE "[ \t\r\n]+$" "" _text "${_text}")
    string(FIND "${_text}" "\n" _eol)
    if (_eol EQUAL -1)
        set(_first "${_text}")
    else()
        string(SUBSTRING "${_text}" 0 ${_eol} _first)
    endif()
    set(${firstVar} "${_first}" PARENT_SCOPE)
    set(${fullVar} "${_text}" PARENT_SCOPE)
    set(${okVar} TRUE PARENT_SCOPE)
endfunction()

# supersonic_shader_is_pin(<first line of --version> <shaderc pin, e.g. v2026.3> <out>)
function(supersonic_shader_is_pin first shadercPin outVar)
    set(_want "shaderc ${shadercPin}")
    string(LENGTH "${_want}" _wantLength)
    string(LENGTH "${first}" _haveLength)
    set(_is FALSE)
    if (_haveLength GREATER_EQUAL _wantLength)
        string(SUBSTRING "${first}" 0 ${_wantLength} _head)
        if ("${_head}" STREQUAL "${_want}")
            if (_haveLength EQUAL _wantLength)
                set(_is TRUE)
            else()
                string(SUBSTRING "${first}" ${_wantLength} 1 _next)
                if ("${_next}" STREQUAL " " OR "${_next}" STREQUAL "\t")
                    set(_is TRUE)
                endif()
            endif()
        endif()
    endif()
    set(${outVar} ${_is} PARENT_SCOPE)
endfunction()

# supersonic_shader_lock_rows(<lock file> <out count>): how many job rows the lock holds. A lock with a header and no
# rows is the placeholder committed before the first sitting on the owner's PC: "no lock yet".
function(supersonic_shader_lock_rows lockFile outVar)
    set(_count 0)
    if (EXISTS "${lockFile}")
        supersonic_shader_read_text("${lockFile}" _text)
        string(REGEX MATCHALL "(^|\n)[A-Za-z0-9_.-]+\\.spv\t" _rows "${_text}")
        list(LENGTH _rows _count)
    endif()
    set(${outVar} ${_count} PARENT_SCOPE)
endfunction()

# supersonic_shader_guard(<compiler> <shader dir> <scratch dir> <into source> <out dir var> <note var>)
#
# Where the Shaders target should write. Today's behaviour exactly - into <shader dir>, the source tree - when the guard is
# off or the compiler is the pin. A compiler that is not the pin (any other glslc, or glslangValidator, whose -V makes
# different bytes for the same names) writes into <scratch dir> instead, unless <into source> asks for the old behaviour:
# two games already guard themselves against exactly this (Penumbra's GLSL_COMPILER=OFF, after "Ubuntu's glslc rewrote
# every committed blob with different bytes once"), and the engine is the one place that can make it the default.
#
# The guard is OFF while the lock has no rows, and says so. `lock` writes rows only under the compiler the pin names,
# so rows mean the pin's text has been seen to match a real compiler; before that a wrong pin would call the right
# compiler foreign.
function(supersonic_shader_guard compiler shaderDir scratchDir intoSource outDirVar noteVar)
    set(${outDirVar} "${shaderDir}" PARENT_SCOPE)
    if (NOT EXISTS "${shaderDir}/compiler.pin")
        set(${noteVar} "Shader compiler guard: off (no assets/shaders/compiler.pin)" PARENT_SCOPE)
        return()
    endif()
    supersonic_shader_pin_read("${shaderDir}/compiler.pin" _sdk _shaderc _pinOk)
    if (NOT _pinOk)
        set(${noteVar} "Shader compiler guard: off (assets/shaders/compiler.pin has no 'sdk' and 'shaderc' lines)" PARENT_SCOPE)
        return()
    endif()
    supersonic_shader_lock_rows("${shaderDir}/shaders.lock" _rows)
    if (_rows EQUAL 0)
        set(${noteVar}
            "Shader compiler guard: off (assets/shaders/shaders.lock has no rows yet; the first sitting on the owner's PC writes them)"
            PARENT_SCOPE)
        return()
    endif()

    get_filename_component(_name "${compiler}" NAME_WE)
    set(_pinned FALSE)
    set(_why "")
    if (_name MATCHES "^glslang")
        set(_why "${_name} makes different bytes from glslc for the same source")
    else()
        supersonic_shader_compiler_version("${compiler}" _first _full _versionOk)
        if (NOT _versionOk)
            set(_why "it did not answer --version")
        else()
            supersonic_shader_is_pin("${_first}" "${_shaderc}" _pinned)
            if (NOT _pinned)
                set(_why "it says '${_first}' and the pin is 'shaderc ${_shaderc}' (SDK ${_sdk})")
            endif()
        endif()
    endif()

    if (_pinned)
        set(${noteVar} "Shader compiler guard: on; the compiler is the pin (shaderc ${_shaderc}, SDK ${_sdk}), so blobs are written into assets/shaders" PARENT_SCOPE)
    elseif (intoSource)
        set(${noteVar}
            "Shader compiler guard: on; the compiler is NOT the pin (${_why}); SUPERSONIC_SHADERS_INTO_SOURCE=ON, so its bytes go into assets/shaders anyway"
            PARENT_SCOPE)
    else()
        set(${outDirVar} "${scratchDir}" PARENT_SCOPE)
        set(${noteVar}
            "Shader compiler guard: on; the compiler is NOT the pin (${_why}). The Shaders target writes into ${scratchDir}, not assets/shaders: a GLSL edit will NOT reach a run built that way. Use `tools/shaders.sh scratch` for a run folder, or -DSUPERSONIC_SHADERS_INTO_SOURCE=ON to write the source tree anyway"
            PARENT_SCOPE)
    endif()
endfunction()
