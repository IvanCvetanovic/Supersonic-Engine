# test_shaderlock: the shader build path's tool (tools/ShaderTool.cmake), its job table (cmake/ShaderJobs.cmake), the
# compiler pin and the lock, held to what they promise. ctest runs it as
#
#   cmake -DENGINE_DIR=<engine root> -DWORK=<scratch directory> -DFAKE_GLSLC=<fake glslc> -P run_shaderlock_test.cmake
#
# It needs no GPU and no real glslc. What it needs from a compiler (the tool's verify, build, lock and scratch
# commands) it gets from tests/shaderlock/fake_glslc.cpp, a pure function of the source, the defines and the includes
# that prints a pinned compiler's --version. Without -DFAKE_GLSLC the legs that run a compiler are NOT RUN, and a run that
# leaves any group out ends with a `SKIPPED:` line instead of a plain summary, which tests/CMakeLists.txt makes ctest list
# as Skipped: a smaller test, never a green one by another name. (A -DFAKE_GLSLC that names a file that is not there is a
# failure, not a skip: ctest always passes it.)
#
# Every tree it works on is a COPY under WORK. The committed blobs and the committed lock are read and never written.
#
# The tool is a cmake -P script and a cmake -P script cannot choose its exit status (0, or 1 for a fatal error), so the
# tool ends every run with `shadertool-exit: <code> <word>` and tools/shaders.sh turns that into the process status.
# This test reads that line: 0 ok, 1 stale or different, 2 blob drift, 3 usage or an environment that cannot answer.
#
# Written on CMake 3.28 and meant to hold on the 3.20 floor and on 4.x (the owner's PC runs 4.3.1): nothing newer than
# 3.20 is used here or in the tool.

cmake_minimum_required(VERSION 3.20)

if (NOT ENGINE_DIR OR NOT WORK)
    message(FATAL_ERROR "run_shaderlock_test.cmake needs -DENGINE_DIR=<engine root> and -DWORK=<a scratch directory>")
endif()

set(TOOL "${ENGINE_DIR}/tools/ShaderTool.cmake")
set(REAL_SHADERS "${ENGINE_DIR}/assets/shaders")
set(THIS_SCRIPT "${CMAKE_CURRENT_LIST_FILE}")
# WORK/w is emptied below, and WORK may not be the checkout or a folder the checkout is in all the same (a -DWORK typed by
# hand on the owner's PC could be either). The java suite avoids the question by removing only a folder it names itself. Compared as places and
# not as text, with the tool's own walk (st_real_path: links, junctions, and `..` as the system takes it), because
# file(REMOVE_RECURSE) goes where the system goes: <a link into the checkout>/.. is the checkout on POSIX, and a CMake
# realpath on Windows follows no link at all. The tool is the one beside this script, whatever -DENGINE_DIR says.
set(SHADER_AS_LIBRARY ON)
include("${CMAKE_CURRENT_LIST_DIR}/../../tools/ShaderTool.cmake")
unset(SHADER_AS_LIBRARY)
st_real_path("${WORK}" _workReal _workErr)
foreach (_protected IN ITEMS "${ENGINE_DIR}" "${THIS_SCRIPT}")
    st_real_path("${_protected}" _protectedReal _protectedErr)
    if (NOT "${_workErr}${_protectedErr}" STREQUAL "")
        message(FATAL_ERROR "run_shaderlock_test.cmake: cannot tell where -DWORK=${WORK} or ${_protected} leads, and this test "
                            "removes what is under WORK/w first, so it removes nothing: ${_workErr}${_protectedErr}")
    endif()
    st_is_or_holds("${_workReal}" "${_protectedReal}" _holds)
    if (_holds)
        message(FATAL_ERROR "run_shaderlock_test.cmake: -DWORK=${WORK} is, or holds, ${_protectedReal}, and this test would remove "
                            "WORK/w there first. Give it a folder of its own, such as <build>/tests/test_shaderlock.")
    endif()
endforeach()
# Only a folder of this test's own inside WORK is emptied: a -DWORK naming a folder of the checkout (docs, assets/shaders)
# passes the guard above and loses nothing.
set(WORK "${WORK}/w")
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

set_property(GLOBAL PROPERTY ST_CHECKS 0)
set_property(GLOBAL PROPERTY ST_FAILS 0)
set_property(GLOBAL PROPERTY ST_NOTRUN 0)

# ---------------------------------------------------------------------------------------------------------------------
# What a check is
# ---------------------------------------------------------------------------------------------------------------------

function(st_count what pass detail)
    get_property(_n GLOBAL PROPERTY ST_CHECKS)
    math(EXPR _n "${_n}+1")
    set_property(GLOBAL PROPERTY ST_CHECKS ${_n})
    if (NOT pass)
        get_property(_f GLOBAL PROPERTY ST_FAILS)
        math(EXPR _f "${_f}+1")
        set_property(GLOBAL PROPERTY ST_FAILS ${_f})
        message("FAIL: ${what}\n      ${detail}")
    endif()
endfunction()

function(ok what value)
    if (value)
        st_count("${what}" TRUE "")
    else()
        st_count("${what}" FALSE "expected true, got '${value}'")
    endif()
endfunction()

function(eq what actual expected)
    if ("${actual}" STREQUAL "${expected}")
        st_count("${what}" TRUE "")
    else()
        st_count("${what}" FALSE "expected '${expected}', got '${actual}'")
    endif()
endfunction()

function(has what text needle)
    string(FIND "${text}" "${needle}" _at)
    if (_at GREATER -1)
        st_count("${what}" TRUE "")
    else()
        st_count("${what}" FALSE "expected to find '${needle}' in:\n${text}")
    endif()
endfunction()

function(hasnt what text needle)
    string(FIND "${text}" "${needle}" _at)
    if (_at EQUAL -1)
        st_count("${what}" TRUE "")
    else()
        st_count("${what}" FALSE "expected NOT to find '${needle}' in:\n${text}")
    endif()
endfunction()

function(exists what path)
    if (EXISTS "${path}")
        st_count("${what}" TRUE "")
    else()
        st_count("${what}" FALSE "expected ${path} to exist")
    endif()
endfunction()

function(not_run what)
    get_property(_n GLOBAL PROPERTY ST_NOTRUN)
    math(EXPR _n "${_n}+1")
    set_property(GLOBAL PROPERTY ST_NOTRUN ${_n})
    message("NOT RUN: ${what}")
endfunction()

# A symlink <link> holding <target>. <okVar> is FALSE where this machine cannot make one (Windows without Developer Mode).
function(make_link target link okVar)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E create_symlink "${target}" "${link}" RESULT_VARIABLE _rc
        OUTPUT_QUIET ERROR_QUIET)
    if (_rc EQUAL 0 AND IS_SYMLINK "${link}")
        set(${okVar} TRUE PARENT_SCOPE)
    else()
        set(${okVar} FALSE PARENT_SCOPE)
    endif()
endfunction()

# CMake 3.31.6 on Windows answers get_filename_component(REALPATH) from the text of the path (GetFullPathNameW): no link is
# followed. While SIMULATE_LEXICAL_REALPATH is ON, run_tool and guard_case run their script through this wrapper, which makes
# any host answer the same way, so a guard that leans on REALPATH fails here and not first on the owner's PC.
set(LEXICAL_WRAPPER "${WORK}/lexical-realpath.cmake")
file(WRITE "${LEXICAL_WRAPPER}" [==[
function(get_filename_component var path mode)
    set(_mode "${mode}")
    if ("${_mode}" STREQUAL "REALPATH")
        set(_mode ABSOLUTE)
    endif()
    _get_filename_component(_answer "${path}" ${_mode} ${ARGN})
    set(${var} "${_answer}" PARENT_SCOPE)
endfunction()
include("${SIM_SCRIPT}")
]==])

# The cmake arguments that run <script>.
function(script_args script outVar)
    if (SIMULATE_LEXICAL_REALPATH)
        set(${outVar} "-DSIM_SCRIPT=${script}" -P "${LEXICAL_WRAPPER}" PARENT_SCOPE)
    else()
        set(${outVar} -P "${script}" PARENT_SCOPE)
    endif()
endfunction()

# ---------------------------------------------------------------------------------------------------------------------
# Running the tool, and reading what it said
# ---------------------------------------------------------------------------------------------------------------------

# run_tool(<prefix> <tree> <command> [extra cmake -D arguments...]) sets <prefix>_OUT (stdout and stderr together),
# <prefix>_STDOUT, <prefix>_EXIT (the number on the shadertool-exit line, or "none") and <prefix>_WORD.
function(run_tool prefix tree command)
    script_args("${TOOL}" _script)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DSHADER_CMD=${command}" "-DSHADER_ENGINE_DIR=${tree}" ${ARGN} ${_script}
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    set(_all "${_out}\n${_err}")
    set(_exit "none")
    set(_word "")
    string(REGEX MATCH "shadertool-exit: ([0-9]+) ([a-z-]+)" _m "${_all}")
    if (_m)
        set(_exit "${CMAKE_MATCH_1}")
        set(_word "${CMAKE_MATCH_2}")
    endif()
    # The process status agrees with the line: 0 only for an exit line of 0.
    if ((_rc EQUAL 0 AND NOT "${_exit}" STREQUAL "0") OR (NOT _rc EQUAL 0 AND "${_exit}" STREQUAL "0"))
        set(_exit "disagrees-with-rc-${_rc}")
    endif()
    set(${prefix}_OUT "${_all}" PARENT_SCOPE)
    set(${prefix}_STDOUT "${_out}" PARENT_SCOPE)
    set(${prefix}_EXIT "${_exit}" PARENT_SCOPE)
    set(${prefix}_WORD "${_word}" PARENT_SCOPE)
endfunction()

# The output names the tool put in <class> (CLEAN, STALE, COVERED, BLOB-DRIFT) at the start of a status line, sorted.
function(class_list text class outVar)
    string(REGEX MATCHALL "(^|\n)${class} +[A-Za-z0-9_.-]+" _lines "${text}")
    set(_names "")
    foreach (_line IN LISTS _lines)
        string(REGEX REPLACE "^\n?${class} +" "" _name "${_line}")
        list(APPEND _names "${_name}")
    endforeach()
    list(SORT _names)
    set(${outVar} "${_names}" PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------------------------------------------------
# Trees to work on
# ---------------------------------------------------------------------------------------------------------------------

# A copy of the engine's shader inputs under WORK/<name>: assets/shaders (sources, includes, blobs, pin, lock), the job
# table, ci.yml and an empty handoff folder. Another asset (a scene) is there so scratch has something to link.
function(make_tree name)
    set(_root "${WORK}/${name}")
    file(REMOVE_RECURSE "${_root}")
    file(MAKE_DIRECTORY "${_root}/assets/scenes" "${_root}/cmake" "${_root}/docs/handoffs/shaders"
                        "${_root}/.github/workflows")
    file(COPY "${REAL_SHADERS}" DESTINATION "${_root}/assets")
    # The copy gets a lock of its own: a header and no rows, which is what these checks mean by "no lock yet". The
    # committed lock is the placeholder until the first sitting on the owner's PC and holds a row per job from then on; a test
    # that read it would go red at the moment the owner writes it. (`make_tree(name REAL_LOCK)` keeps the committed one.)
    if (NOT "${ARGV1}" STREQUAL "REAL_LOCK")
        file(WRITE "${_root}/assets/shaders/shaders.lock" "# test placeholder: a header and no rows\n")
    endif()
    file(COPY "${ENGINE_DIR}/cmake/ShaderJobs.cmake" DESTINATION "${_root}/cmake")
    file(COPY "${ENGINE_DIR}/.github/workflows/ci.yml" DESTINATION "${_root}/.github/workflows")
    file(WRITE "${_root}/assets/scenes/x.scene" "a scene\n")
    set(${name}_ROOT "${_root}" PARENT_SCOPE)
endfunction()

function(read_text path outVar)
    file(READ "${path}" _t)
    string(REPLACE "\r\n" "\n" _t "${_t}")
    set(${outVar} "${_t}" PARENT_SCOPE)
endfunction()

# Rewrites a text file with CRLF line endings, as a Windows checkout with core.autocrlf=true has it.
function(to_crlf path)
    read_text("${path}" _t)
    string(REPLACE "\n" "\r\n" _t "${_t}")
    file(WRITE "${path}" "${_t}")
endfunction()

function(append_text path text)
    file(APPEND "${path}" "${text}")
endfunction()

function(pin_sdk root outVar)
    read_text("${root}/assets/shaders/compiler.pin" _pin)
    string(REGEX MATCH "(^|\n)sdk ([^\n]*)" _m "${_pin}")
    set(${outVar} "${CMAKE_MATCH_2}" PARENT_SCOPE)
endfunction()

# The lock the tool would write for the tree as it stands, built here from the tool's `digests` rows (compiler-free).
function(write_lock root)
    run_tool(DG "${root}" digests)
    pin_sdk("${root}" _sdk)
    set(_text "# test lock\n# compiler: shaderc v2026.3 v2026.3\n# sdk: ${_sdk}\n")
    string(REGEX MATCHALL "(^|\n)[A-Za-z0-9_.-]+\\.spv\t[0-9a-f]+\t[0-9a-f]+" _rows "${DG_STDOUT}")
    foreach (_row IN LISTS _rows)
        string(REGEX REPLACE "^\n" "" _row "${_row}")
        string(APPEND _text "${_row}\n")
    endforeach()
    file(WRITE "${root}/assets/shaders/shaders.lock" "${_text}")
    list(LENGTH _rows _n)
    set(WRITE_LOCK_ROWS ${_n} PARENT_SCOPE)
endfunction()

function(write_handoff root fname status stale mustNot)
    file(WRITE "${root}/docs/handoffs/shaders/${fname}"
        "# A test handoff\n\nStatus: ${status}\nBranch: shaders/wave-test\nBase: 0000000\nHead: 0000000\n"
        "Stale-jobs: ${stale}\nMay-change: ${stale}\nMust-not-change: ${mustNot}\n\n## Items\n\nNothing.\n\n## Outcome\n\n")
endfunction()

# Two pins, each written once. Literals on purpose, not derived from the table: a job added or an include reached by one
# more source has to be said here. SHADER_JOB_COUNT is the number of rows of cmake/ShaderJobs.cmake; SCENE_UBO_JOBS is the
# jobs whose source reaches scene_ubo.glsl, so that an edit to it makes exactly these stale. The counts below follow.
set(SHADER_JOB_COUNT 23)
set(SCENE_UBO_JOBS vert.spv frag.spv frag_compact.spv world_shape_vert.spv grid_vert.spv sky_vert.spv sky_frag.spv
    surface_lava.spv surface_hologram.spv surface_shield.spv)
list(SORT SCENE_UBO_JOBS)
list(LENGTH SCENE_UBO_JOBS SCENE_UBO_COUNT)
math(EXPR OTHER_JOB_COUNT "${SHADER_JOB_COUNT} - ${SCENE_UBO_COUNT}")
# A pending handoff that lists two of them leaves this many of them uncovered.
math(EXPR UBO_UNCOVERED_COUNT "${SCENE_UBO_COUNT} - 2")

# ---------------------------------------------------------------------------------------------------------------------
# 0. The test removes WORK; it must refuse a WORK that would take the checkout with it
# ---------------------------------------------------------------------------------------------------------------------

# A -DWORK typed by hand (the owner's PC runs this once on its own, tests/handoff P3) that is the checkout, or a folder the
# checkout is in, would be emptied by the first line of this file. Each run below is this same script pointed at a stand-in
# "engine" that holds one sentinel file; the script must stop with an error and leave the sentinel where it was. A fourth
# argument is what the error must say, when it is not the usual refusal.
function(guard_case name engine workDir)
    set(_why "would remove")
    if (ARGC GREATER 3)
        set(_why "${ARGV3}")
    endif()
    script_args("${THIS_SCRIPT}" _script)
    file(WRITE "${engine}/sentinel.txt" "still here\n")
    # The inner run must not start guard cases of its own: were the guard missing it would go on into this section and
    # call itself again without end.
    set(ENV{SHADERLOCK_GUARD_CASE} "1")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DENGINE_DIR=${engine}" "-DWORK=${workDir}" ${_script}
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _err TIMEOUT 60)
    unset(ENV{SHADERLOCK_GUARD_CASE})
    if (_rc EQUAL 0)
        st_count("${name}: the script stops with an error" FALSE "it exited 0")
    else()
        st_count("${name}: the script stops with an error" TRUE "")
    endif()
    exists("${name}: ... and the engine folder's own file is still there" "${engine}/sentinel.txt")
    # CMake wraps a FATAL_ERROR's text, and where it breaks depends on how long the paths in it are: at some lengths the two
    # words were on two lines and the case failed for where the scratch folder happened to be. Line breaks are folded first.
    string(REGEX REPLACE "[ \t\r\n]+" " " _said "${_out}${_err}")
    has("${name}: ... and the error says why" "${_said}" "${_why}")
endfunction()
if (NOT "$ENV{SHADERLOCK_GUARD_CASE}" STREQUAL "1")
    set(_guardOuter "${WORK}/guard/outer")
    file(MAKE_DIRECTORY "${_guardOuter}/inner")
    guard_case("-DWORK equal to -DENGINE_DIR" "${_guardOuter}/inner" "${_guardOuter}/inner")
    guard_case("-DWORK a folder -DENGINE_DIR is inside" "${_guardOuter}/inner" "${_guardOuter}")
    guard_case("-DWORK spelled with a .. that comes back to -DENGINE_DIR" "${_guardOuter}/inner"
               "${_guardOuter}/inner/../inner")
    # Through links, with a realpath that follows none (see LEXICAL_WRAPPER). Every link here leads into WORK/guard, so a
    # guard that let one through removes a stand-in and nothing else.
    set(SIMULATE_LEXICAL_REALPATH ON)
    set(_links "${WORK}/guard/links")
    file(MAKE_DIRECTORY "${_links}" "${_guardOuter}/inner/sub")
    # One link for each case: a guard that let a -DWORK link through would replace that link by a folder, and a later case
    # sharing it would no longer be going through a link.
    make_link("${_guardOuter}/inner" "${_links}/as-work" _asWork)
    make_link("${_guardOuter}" "${_links}/to-outer" _toOuter)
    make_link("${_guardOuter}/inner" "${_links}/as-engine" _asEngine)
    make_link("${_guardOuter}/inner/sub" "${_links}/to-sub" _toSub)
    make_link("${_links}/loop-b" "${_links}/loop-a" _loopA)
    make_link("${_links}/loop-a" "${_links}/loop-b" _loopB)
    if (_asWork AND _toOuter AND _asEngine AND _toSub AND _loopA AND _loopB)
        guard_case("-DWORK a link to -DENGINE_DIR" "${_guardOuter}/inner" "${_links}/as-work")
        guard_case("-DWORK reached through a link to the folder above -DENGINE_DIR" "${_guardOuter}/inner"
                   "${_links}/to-outer/inner")
        guard_case("-DENGINE_DIR reached through a link into -DWORK" "${_links}/as-engine" "${_guardOuter}/inner")
        # POSIX only: there `..` after a link is the parent of what the link leads to, and that is what would be emptied.
        # Windows takes `..` off the text first, so the same spelling names the folder the link is in.
        if (NOT CMAKE_HOST_WIN32)
            file(MAKE_DIRECTORY "${_guardOuter}/inner/sub")
            guard_case("-DWORK <a link into -DENGINE_DIR>/.." "${_guardOuter}/inner" "${_links}/to-sub/..")
        endif()
        guard_case("-DWORK in a loop of links" "${_guardOuter}/inner" "${_links}/loop-a/work" "cannot tell where")
    else()
        not_run("the guard on -DWORK through links: this machine cannot make a symlink")
    endif()
    set(SIMULATE_LEXICAL_REALPATH OFF)
endif()

# ---------------------------------------------------------------------------------------------------------------------
# I. Where a path leads (the walk the guard above and `scratch` both stand on)
# ---------------------------------------------------------------------------------------------------------------------

message("== I. where a path leads")

# What Windows' READ_SYMLINK and a person there can hand over, under Windows' rules, on any host. "" expected: refused.
function(plain_case raw expected)
    st_plain_path("${raw}" TRUE _p _ok)
    if ("${expected}" STREQUAL "")
        eq("Windows spelling '${raw}' has no drive or share form" "${_ok}" FALSE)
    else()
        eq("Windows spelling '${raw}' is accepted" "${_ok}" TRUE)
        eq("Windows spelling '${raw}'" "${_p}" "${expected}")
    endif()
endfunction()
plain_case("\\??\\C:\\dir\\sub" "C:/dir/sub")                 # a junction, and an absolute symlink
plain_case("\\\\?\\C:\\dir" "C:/dir")
plain_case("\\\\.\\C:\\dir" "C:/dir")
plain_case("\\??\\UNC\\server\\share\\x" "//server/share/x")
plain_case("\\\\?\\UNC\\server\\share" "//server/share")
plain_case("\\\\server\\share\\x" "//server/share/x")
plain_case("..\\up\\dir" "../up/dir")                         # a relative symlink
plain_case("D:/plain" "D:/plain")
plain_case("\\??\\Volume{0f2a}\\" "")
plain_case("\\??\\GLOBALROOT\\Device\\x" "")
plain_case("C:beside" "")
plain_case("" "")
st_plain_path("a\\b" FALSE _p _ok)
eq("elsewhere a backslash is part of a name" "${_p}" "a\\b")

function(holds_case outer inner expected)
    st_is_or_holds("${outer}" "${inner}" _is)
    eq("'${outer}' is or holds '${inner}'" "${_is}" ${expected})
endfunction()
holds_case("/a" "/a" TRUE)
holds_case("/a" "/a/b" TRUE)
holds_case("/a" "/ab" FALSE)
holds_case("/a/b" "/a" FALSE)
holds_case("/" "/home/x" TRUE)
holds_case("c:/" "c:/x" TRUE)

# The guard's own question for -DWORK=<the root of the disk>, asked without running it: what it would get wrong, it would
# get wrong by removing everything.
if (CMAKE_HOST_WIN32)
    string(SUBSTRING "${ENGINE_DIR}" 0 3 _diskRoot)
else()
    set(_diskRoot "/")
endif()
st_real_path("${_diskRoot}" _rootReal _rootErr)
st_real_path("${ENGINE_DIR}" _engineReal _engineErr)
eq("the root of the disk can be placed" "${_rootErr}${_engineErr}" "")
holds_case("${_rootReal}" "${_engineReal}" TRUE)

# The walk over real links. A `;` and a `[` in a name must not split or join it.
set(_rv "${WORK}/resolve")
file(MAKE_DIRECTORY "${_rv}/real/dir" "${_rv}/sub" "${_rv}/odd;[name")
st_real_path("${_rv}" _base _e)      # WORK may itself be reached through a link
function(leads_to what path expected)
    st_real_path("${path}" _got _err)
    eq("${what}: no error" "${_err}" "")
    eq("${what}" "${_got}" "${expected}")
endfunction()
make_link("${_rv}/real" "${_rv}/one" _one)
make_link("${_rv}/one" "${_rv}/two" _two)
make_link("${_rv}/real/not-yet" "${_rv}/dangling" _dangling)
make_link("${_rv}/odd;[name" "${_rv}/to-odd" _odd)
make_link("${_rv}/loop-b" "${_rv}/loop-a" _loopA)
make_link("${_rv}/loop-a" "${_rv}/loop-b" _loopB)
if (_one AND _two AND _dangling AND _odd AND _loopA AND _loopB)
    leads_to("a link to a link, and a tail that does not exist" "${_rv}/two/dir/new/file" "${_base}/real/dir/new/file")
    leads_to("a link to something that does not exist yet is followed" "${_rv}/dangling" "${_base}/real/not-yet")
    leads_to("a name with a ; and a [ in it stays one name" "${_rv}/to-odd/x" "${_base}/odd;[name/x")
    st_real_path("${_rv}/loop-a/x" _got _err)
    eq("a loop of links has no answer" "${_got}" "")
    has("... and says why" "${_err}" "loop")
    if (NOT CMAKE_HOST_WIN32)    # CMake makes every link's target absolute on Windows
        make_link("real/dir" "${_rv}/relative" _r1)
        make_link("../relative" "${_rv}/sub/up" _r2)
        make_link("sub/up/../dir" "${_rv}/through" _r3)
        ok("the relative links were made" "_r1 AND _r2 AND _r3")
        leads_to("a relative link to a relative link, seen from where each one is" "${_rv}/sub/up/x" "${_base}/real/dir/x")
        leads_to(".. after a link is the parent of what it leads to" "${_rv}/relative/.." "${_base}/real")
        leads_to(".. inside a link's target likewise" "${_rv}/through" "${_base}/real/dir")
    endif()
else()
    not_run("the walk over links: this machine cannot make a symlink")
endif()

# A check on the check: under the wrapper a realpath really does follow no link, or the cases that rely on it show nothing.
if (_one)
    file(WRITE "${WORK}/ask-realpath.cmake"
        "get_filename_component(_r \"\${ASK}\" REALPATH)\nmessage(\"answer=\${_r}\")\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DASK=${_rv}/one" "-DSIM_SCRIPT=${WORK}/ask-realpath.cmake" -P "${LEXICAL_WRAPPER}"
        ERROR_VARIABLE _asked)
    get_filename_component(_oneAsText "${_rv}/one" ABSOLUTE)
    has("under the wrapper, REALPATH leaves a link as it was" "${_asked}" "answer=${_oneAsText}")
endif()

# ---------------------------------------------------------------------------------------------------------------------
# A. One job table
# ---------------------------------------------------------------------------------------------------------------------

message("== A. the job table")
exists("cmake/ShaderJobs.cmake exists" "${ENGINE_DIR}/cmake/ShaderJobs.cmake")
exists("tools/ShaderTool.cmake exists" "${TOOL}")
exists("tools/shaders.sh exists" "${ENGINE_DIR}/tools/shaders.sh")
exists("assets/shaders/compiler.pin exists" "${REAL_SHADERS}/compiler.pin")
exists("assets/shaders/shaders.lock exists" "${REAL_SHADERS}/shaders.lock")
exists("docs/handoffs/shaders/TEMPLATE.md exists" "${ENGINE_DIR}/docs/handoffs/shaders/TEMPLATE.md")
# The tool does not ask CMake where a path leads: on Windows its realpath follows no link (ShaderTool.cmake says why).
if (EXISTS "${TOOL}")
    file(STRINGS "${TOOL}" _asks REGEX "^[^#]*(get_filename_component.*REALPATH|file\\(REAL_PATH)")
    eq("tools/ShaderTool.cmake calls no CMake realpath" "${_asks}" "")
endif()

set(TABLE_OUTS "")
set(TABLE_SRCS "")
if (EXISTS "${ENGINE_DIR}/cmake/ShaderJobs.cmake")
    include("${ENGINE_DIR}/cmake/ShaderJobs.cmake")
    list(LENGTH SUPERSONIC_SHADER_JOBS _rows)
    eq("the table has ${SHADER_JOB_COUNT} jobs" "${_rows}" ${SHADER_JOB_COUNT})
    foreach (_row IN LISTS SUPERSONIC_SHADER_JOBS)
        supersonic_shader_job_split("${_row}" _s _o _a)
        list(APPEND TABLE_SRCS "${_s}")
        list(APPEND TABLE_OUTS "${_o}")
        exists("the source ${_s} exists" "${REAL_SHADERS}/${_s}")
        exists("the committed blob ${_o} exists" "${REAL_SHADERS}/${_o}")
    endforeach()
    set(_unique "${TABLE_OUTS}")
    list(REMOVE_DUPLICATES _unique)
    list(LENGTH _unique _nu)
    list(LENGTH TABLE_OUTS _no)
    eq("no two jobs write the same blob" "${_nu}" "${_no}")

    # The table is the .spv files on disk, and every shader source on disk is compiled by some job.
    file(GLOB _spvOnDisk RELATIVE "${REAL_SHADERS}" "${REAL_SHADERS}/*.spv")
    list(SORT _spvOnDisk)
    set(_sortedOuts "${TABLE_OUTS}")
    list(SORT _sortedOuts)
    eq("the table's outputs are exactly the .spv files on disk" "${_sortedOuts}" "${_spvOnDisk}")
    file(GLOB _srcOnDisk RELATIVE "${REAL_SHADERS}" "${REAL_SHADERS}/*.vert" "${REAL_SHADERS}/*.frag"
                                                    "${REAL_SHADERS}/*.comp")
    list(SORT _srcOnDisk)
    set(_sortedSrcs "${TABLE_SRCS}")
    list(REMOVE_DUPLICATES _sortedSrcs)
    list(SORT _sortedSrcs)
    eq("every shader source on disk is compiled by a job and every job's source is on disk" "${_sortedSrcs}"
       "${_srcOnDisk}")

    # CMakeLists.txt registers THIS table and keeps none of its own.
    file(READ "${ENGINE_DIR}/CMakeLists.txt" _top)
    has("CMakeLists.txt includes the table" "${_top}" "cmake/ShaderJobs.cmake")
    hasnt("CMakeLists.txt keeps no private SHADER_JOBS list" "${_top}" "set(SHADER_JOBS")

    # What the tool prints is the table: the same rows, in order, with the arguments of the define job.
    run_tool(JOBS "${ENGINE_DIR}" jobs)
    eq("jobs exits 0" "${JOBS_EXIT}" 0)
    set(_expected "")
    foreach (_row IN LISTS SUPERSONIC_SHADER_JOBS)
        supersonic_shader_job_split("${_row}" _s _o _a)
        string(APPEND _expected "${_s}\t${_o}\t${_a}\n")
    endforeach()
    string(REGEX REPLACE "\n+$" "" _expected "${_expected}")
    string(REGEX REPLACE "\n+$" "" _printed "${JOBS_STDOUT}")
    eq("jobs prints the table, row for row" "${_printed}" "${_expected}")
    has("the define job keeps its argument" "${JOBS_STDOUT}" "frag_compact.spv\t-DSCENE_SPRITES_COMPACT")
endif()

# ---------------------------------------------------------------------------------------------------------------------
# B. What a digest hashes: CRLF and LF alike, and a source that is hostile to CMake strings
# ---------------------------------------------------------------------------------------------------------------------

message("== B. digests")

# A hand-written table, so the sources can be exactly what is wanted.
function(make_hazard_tree name crlf)
    set(_root "${WORK}/${name}")
    file(REMOVE_RECURSE "${_root}")
    file(MAKE_DIRECTORY "${_root}/assets/shaders" "${_root}/cmake" "${_root}/docs/handoffs/shaders")
    file(WRITE "${_root}/cmake/ShaderJobs.cmake"
        "set(SUPERSONIC_SHADER_JOBS\n    \"hazard.frag|hazard.spv|\"\n    \"inc.frag|inc.spv|-DX=1\"\n)\n")
    # ; [ ] \ ${} $ # " and a comment in UTF-8: what the CMake string commands are most likely to mangle.
    set(_hazard "#version 450\n// semi; [bracket] ]open[ back\\slash \${NOT_A_VARIABLE} $ \"quoted\" \\n \\\\ \\\;\n")
    string(APPEND _hazard "// Zażółć gęślą jaźń, 日本語, é, ü, é\n")
    string(APPEND _hazard "layout(location = 0) out vec4 c; void main() { c = vec4(1.0); }\n")
    set(_inc "#version 450\n#include \"shared.glsl\"\nvoid main() { }\n")
    set(_shared "// shared; [x]\nfloat f(float a) { return a; }\n")
    if (crlf)
        string(REPLACE "\n" "\r\n" _hazard "${_hazard}")
        string(REPLACE "\n" "\r\n" _inc "${_inc}")
        string(REPLACE "\n" "\r\n" _shared "${_shared}")
    endif()
    file(WRITE "${_root}/assets/shaders/hazard.frag" "${_hazard}")
    file(WRITE "${_root}/assets/shaders/inc.frag" "${_inc}")
    file(WRITE "${_root}/assets/shaders/shared.glsl" "${_shared}")
    file(WRITE "${_root}/assets/shaders/hazard.spv" "blob\n")
    file(WRITE "${_root}/assets/shaders/inc.spv" "blob2\n")
    file(WRITE "${_root}/assets/shaders/compiler.pin" "sdk 1.4.357.0\nshaderc v2026.3\n")
    file(WRITE "${_root}/assets/shaders/shaders.lock" "# placeholder\n")
    set(${name}_ROOT "${_root}" PARENT_SCOPE)
endfunction()

function(digest_of root output outVar)
    run_tool(DGX "${root}" digests)
    string(REGEX MATCH "(^|\n)${output}\t([0-9a-f]+)\t" _m "${DGX_STDOUT}")
    set(${outVar} "${CMAKE_MATCH_2}" PARENT_SCOPE)
endfunction()

make_hazard_tree(hz_lf FALSE)
make_hazard_tree(hz_crlf TRUE)
digest_of("${hz_lf_ROOT}" hazard.spv _lfDigest)
digest_of("${hz_crlf_ROOT}" hazard.spv _crlfDigest)
ok("a digest was produced for the hazard source" _lfDigest)
eq("CRLF and LF copies of one source (; [ ] \\ \${} and non-ASCII) have the same input digest" "${_crlfDigest}"
   "${_lfDigest}")
digest_of("${hz_lf_ROOT}" inc.spv _lfInc)
digest_of("${hz_crlf_ROOT}" inc.spv _crlfInc)
ok("a digest was produced for the job with an include" _lfInc)
eq("the same through an #include" "${_crlfInc}" "${_lfInc}")

# The definition of the digest, computed here a different way: the canonical text written to a file and hashed with
# file(SHA256), which has no string handling in it to go wrong.
file(READ "${hz_lf_ROOT}/assets/shaders/hazard.frag" _src)
# NEWLINE_STYLE UNIX: file(WRITE) writes CRLF on Windows, and the digest is of the LF text.
file(CONFIGURE OUTPUT "${WORK}/canonical.txt" CONTENT "shader-input-v1\nargs: \nfile: hazard.frag\n${_src}\n" @ONLY NEWLINE_STYLE UNIX)
file(SHA256 "${WORK}/canonical.txt" _viaFile)
eq("the digest is the sha256 of the canonical text, hashed by file(SHA256)" "${_lfDigest}" "${_viaFile}")

file(READ "${hz_lf_ROOT}/assets/shaders/inc.frag" _incSrc)
file(READ "${hz_lf_ROOT}/assets/shaders/shared.glsl" _sharedSrc)
file(CONFIGURE OUTPUT "${WORK}/canonical2.txt"
    CONTENT "shader-input-v1\nargs: -DX=1\nfile: inc.frag\n${_incSrc}\nfile: shared.glsl\n${_sharedSrc}\n" @ONLY NEWLINE_STYLE UNIX)
file(SHA256 "${WORK}/canonical2.txt" _viaFile2)
eq("the same for a source and its include closure, with arguments" "${_lfInc}" "${_viaFile2}")

# What moves a digest: a byte of the source, of the include, or of the arguments.
file(READ "${hz_lf_ROOT}/assets/shaders/hazard.frag" _before)
append_text("${hz_lf_ROOT}/assets/shaders/hazard.frag" "// x\n")
digest_of("${hz_lf_ROOT}" hazard.spv _moved)
if (NOT "${_moved}" STREQUAL "${_lfDigest}")
    st_count("a comment appended to the source moves its digest (value)" TRUE "")
else()
    st_count("a comment appended to the source moves its digest (value)" FALSE "digest unchanged: ${_moved}")
endif()
file(WRITE "${hz_lf_ROOT}/assets/shaders/hazard.frag" "${_before}")
digest_of("${hz_lf_ROOT}" hazard.spv _back)
eq("restoring it restores the digest" "${_back}" "${_lfDigest}")
append_text("${hz_lf_ROOT}/assets/shaders/shared.glsl" "// y\n")
digest_of("${hz_lf_ROOT}" inc.spv _incMoved)
digest_of("${hz_lf_ROOT}" hazard.spv _hazUntouched)
if (NOT "${_incMoved}" STREQUAL "${_lfInc}")
    st_count("a change to an included file moves the including job's digest" TRUE "")
else()
    st_count("a change to an included file moves the including job's digest" FALSE "unchanged: ${_incMoved}")
endif()
eq("and leaves a job that does not include it alone" "${_hazUntouched}" "${_lfDigest}")

# A missing include is a usage error, not a quiet digest of nothing.
file(WRITE "${hz_lf_ROOT}/assets/shaders/inc.frag" "#version 450\n#include \"nowhere.glsl\"\n")
run_tool(MI "${hz_lf_ROOT}" digests)
eq("an include that does not exist is a usage error" "${MI_EXIT}" 3)
has("and names the include" "${MI_OUT}" "nowhere.glsl")

# `#include <name>` is the same dependency as `#include "name"` (glslang's GL_GOOGLE_include_directive takes both, and finds
# the angle form through the -I folders): an edit to what it names must move the job's digest, never leave the job CLEAN.
file(WRITE "${hz_lf_ROOT}/assets/shaders/inc.frag" "#version 450\n#include <angle.glsl>\nvoid main() { }\n")
file(WRITE "${hz_lf_ROOT}/assets/shaders/angle.glsl" "// angle\n")
digest_of("${hz_lf_ROOT}" inc.spv _angleBefore)
append_text("${hz_lf_ROOT}/assets/shaders/angle.glsl" "// edited\n")
digest_of("${hz_lf_ROOT}" inc.spv _angleAfter)
ok("a digest was produced for the job with an angle-bracket include" _angleBefore)
if ("${_angleAfter}" STREQUAL "${_angleBefore}")
    st_count("an edit to a file included as <name> moves the including job's digest" FALSE "unchanged: ${_angleAfter}")
else()
    st_count("an edit to a file included as <name> moves the including job's digest" TRUE "")
endif()
file(WRITE "${hz_lf_ROOT}/assets/shaders/inc.frag" "#version 450\n#include <nowhere.glsl>\n")
run_tool(MA "${hz_lf_ROOT}" digests)
eq("an angle-bracket include that does not exist is a usage error" "${MA_EXIT}" 3)
has("... and names it" "${MA_OUT}" "nowhere.glsl")
# Through a -I folder, which is where glslang looks for the angle form.
file(MAKE_DIRECTORY "${hz_lf_ROOT}/assets/shaders/lib")
file(WRITE "${hz_lf_ROOT}/assets/shaders/lib/deep.glsl" "// deep\n")
file(WRITE "${hz_lf_ROOT}/assets/shaders/inc.frag" "#version 450\n#include <deep.glsl>\nvoid main() { }\n")
read_text("${hz_lf_ROOT}/cmake/ShaderJobs.cmake" _hzJobs)
string(REPLACE "-DX=1" "-DX=1 -Ilib" _hzJobsI "${_hzJobs}")
file(WRITE "${hz_lf_ROOT}/cmake/ShaderJobs.cmake" "${_hzJobsI}")
digest_of("${hz_lf_ROOT}" inc.spv _deepBefore)
append_text("${hz_lf_ROOT}/assets/shaders/lib/deep.glsl" "// edited\n")
digest_of("${hz_lf_ROOT}" inc.spv _deepAfter)
ok("a digest was produced for an <include> found through -I" _deepBefore)
if ("${_deepAfter}" STREQUAL "${_deepBefore}")
    st_count("an edit to a file included as <name> from a -I folder moves the digest" FALSE "unchanged: ${_deepAfter}")
else()
    st_count("an edit to a file included as <name> from a -I folder moves the digest" TRUE "")
endif()

# ---------------------------------------------------------------------------------------------------------------------
# C. Status: clean, stale, drift
# ---------------------------------------------------------------------------------------------------------------------

message("== C. status")
make_tree(st)
set(ST "${st_ROOT}")

# The committed lock is whatever the repository has now: the placeholder (a header and no rows) until the first sitting on
# the owner's PC, and that sitting's rows after it. Either way the tool must call it consistent with the table and the
# pin, and the checks below do not depend on which it is: make_tree gave this copy a placeholder of its own.
make_tree(rl REAL_LOCK)
run_tool(RL "${rl_ROOT}" consistency)
eq("the committed lock is consistent with the table and the pin (a placeholder, or rows that are the jobs')" "${RL_EXIT}" 0)
read_text("${REAL_SHADERS}/shaders.lock" _committedLock)
string(REGEX MATCHALL "(^|\n)[A-Za-z0-9_.-]+\\.spv\t" _committedRows "${_committedLock}")
list(LENGTH _committedRows _nCommitted)
if (_nCommitted EQUAL 0)
    message("   (the committed lock is the placeholder)")
else()
    eq("a populated committed lock has one row per job" "${_nCommitted}" ${SHADER_JOB_COUNT})
    run_tool(RLs "${rl_ROOT}" status)
    eq("... and the committed blobs are CLEAN against it, or a pending handoff covers what is stale" "${RLs_EXIT}" 0)
endif()

# The placeholder is a header and no rows: "no lock yet", and nothing breaks.
run_tool(S0 "${ST}" status)
eq("a lock with a header and no rows is 'no lock yet' and exits 0" "${S0_EXIT}" 0)
eq("... and says so" "${S0_WORD}" "no-lock")
has("... in words" "${S0_OUT}" "no lock yet")
run_tool(S0s "${ST}" status "-DSHADER_STRICT=ON")
eq("STRICT does not pass on a placeholder: a gate with nothing to hold the tree to is not a gate (exit 1)" "${S0s_EXIT}" 1)
eq("... (word)" "${S0s_WORD}" "no-lock")
append_text("${ST}/assets/shaders/shader.vert" "// edited while there is no lock\n")
run_tool(S0b "${ST}" status)
eq("with no lock an edited source is still exit 0 (there is nothing to be stale against)" "${S0b_EXIT}" 0)
read_text("${REAL_SHADERS}/shader.vert" _vertOriginal)
file(WRITE "${ST}/assets/shaders/shader.vert" "${_vertOriginal}")

write_lock("${ST}")
eq("the lock built from the tool's digests has one row per job" "${WRITE_LOCK_ROWS}" ${SHADER_JOB_COUNT})

# The blob column is file(SHA256) of the blob, which the tool is not the one to say.
file(SHA256 "${ST}/assets/shaders/vert.spv" _vertBlobSha)
read_text("${ST}/assets/shaders/shaders.lock" _lockText)
has("the lock's blob digest is file(SHA256) of the blob" "${_lockText}" "\t${_vertBlobSha}\n")

run_tool(S1 "${ST}" status)
eq("a tree equal to its lock is clean (exit)" "${S1_EXIT}" 0)
eq("a tree equal to its lock is clean (word)" "${S1_WORD}" "clean")
class_list("${S1_OUT}" CLEAN _clean)
list(LENGTH _clean _nClean)
eq("all ${SHADER_JOB_COUNT} jobs are CLEAN" "${_nClean}" ${SHADER_JOB_COUNT})

# A source.
append_text("${ST}/assets/shaders/shader.vert" "// a comment\n")
run_tool(S2 "${ST}" status)
eq("a source edited is stale (exit)" "${S2_EXIT}" 1)
class_list("${S2_OUT}" STALE _stale)
eq("only the job that compiles it is STALE" "${_stale}" "vert.spv")
file(WRITE "${ST}/assets/shaders/shader.vert" "${_vertOriginal}")
run_tool(S2b "${ST}" status)
eq("reverting it is clean again" "${S2b_EXIT}" 0)

# An include: the blobs that consume scene_ubo.glsl, and none of the others.
read_text("${REAL_SHADERS}/scene_ubo.glsl" _uboOriginal)
append_text("${ST}/assets/shaders/scene_ubo.glsl" "// a comment in the shared block\n")
run_tool(S3 "${ST}" status)
eq("an include edited is stale (exit)" "${S3_EXIT}" 1)
class_list("${S3_OUT}" STALE _stale)
eq("exactly the ${SCENE_UBO_COUNT} consumers of scene_ubo.glsl are STALE" "${_stale}" "${SCENE_UBO_JOBS}")
class_list("${S3_OUT}" CLEAN _clean)
list(LENGTH _clean _nClean)
eq("and the other ${OTHER_JOB_COUNT} are CLEAN" "${_nClean}" ${OTHER_JOB_COUNT})
file(WRITE "${ST}/assets/shaders/scene_ubo.glsl" "${_uboOriginal}")
run_tool(S3b "${ST}" status)
eq("reverting the include is clean again" "${S3b_EXIT}" 0)

# The surface shader include (HK9): the three sample surface shaders reach it, and nothing else does. A literal list, like the two above.
set(SURFACE_JOBS surface_lava.spv surface_hologram.spv surface_shield.spv)
list(SORT SURFACE_JOBS)
read_text("${REAL_SHADERS}/surface_interface.glsl" _surfaceOriginal)
append_text("${ST}/assets/shaders/surface_interface.glsl" "// a comment in the surface include\n")
run_tool(S3s "${ST}" status)
eq("the surface include edited is stale (exit)" "${S3s_EXIT}" 1)
class_list("${S3s_OUT}" STALE _stale)
eq("exactly the three sample shaders are STALE" "${_stale}" "${SURFACE_JOBS}")
file(WRITE "${ST}/assets/shaders/surface_interface.glsl" "${_surfaceOriginal}")
run_tool(S3sb "${ST}" status)
eq("reverting the surface include is clean again" "${S3sb_EXIT}" 0)

# A job's arguments.
read_text("${ST}/cmake/ShaderJobs.cmake" _jobsOriginal)
string(REPLACE "-DSCENE_SPRITES_COMPACT" "-DSCENE_SPRITES_COMPACT -DSOMETHING_ELSE" _jobsArgs "${_jobsOriginal}")
file(WRITE "${ST}/cmake/ShaderJobs.cmake" "${_jobsArgs}")
run_tool(S4 "${ST}" status)
class_list("${S4_OUT}" STALE _stale)
eq("a job's arguments changed make that job STALE, and only it" "${_stale}" "frag_compact.spv")
eq("... (exit)" "${S4_EXIT}" 1)
file(WRITE "${ST}/cmake/ShaderJobs.cmake" "${_jobsOriginal}")

# A job removed: the lock has a row that no job answers.
string(REGEX REPLACE "[^\n]*\"grid\\.frag\\|grid_frag\\.spv\\|\"[^\n]*\n" "" _jobsRemoved "${_jobsOriginal}")
if ("${_jobsRemoved}" STREQUAL "${_jobsOriginal}")
    st_count("the test removed a job row" FALSE "the pattern matched nothing")
endif()
file(WRITE "${ST}/cmake/ShaderJobs.cmake" "${_jobsRemoved}")
run_tool(S5 "${ST}" status)
eq("a job removed is stale (exit)" "${S5_EXIT}" 1)
class_list("${S5_OUT}" STALE _stale)
eq("the lock row nothing answers is STALE" "${_stale}" "grid_frag.spv")
has("and the line says why" "${S5_OUT}" "no job")
file(WRITE "${ST}/cmake/ShaderJobs.cmake" "${_jobsOriginal}")

# A job added: it has no row.
string(REPLACE "\n)" "\n    \"grid.frag|grid_extra.spv|-DEXTRA\"\n)" _jobsAdded "${_jobsOriginal}")
file(WRITE "${ST}/cmake/ShaderJobs.cmake" "${_jobsAdded}")
file(WRITE "${ST}/assets/shaders/grid_extra.spv" "a blob\n")
run_tool(S6 "${ST}" status)
eq("a job added is stale (exit)" "${S6_EXIT}" 1)
class_list("${S6_OUT}" STALE _stale)
eq("the job with no row is STALE" "${_stale}" "grid_extra.spv")
file(WRITE "${ST}/cmake/ShaderJobs.cmake" "${_jobsOriginal}")
file(REMOVE "${ST}/assets/shaders/grid_extra.spv")
run_tool(S6b "${ST}" status)
eq("and reverting both is clean" "${S6b_EXIT}" 0)

# Blob drift: the source is as the lock says and the bytes are not.
file(READ "${ST}/assets/shaders/sky_vert.spv" _skyBlob HEX)
file(COPY "${ST}/assets/shaders/sky_vert.spv" DESTINATION "${WORK}/saved")
append_text("${ST}/assets/shaders/sky_vert.spv" "x")
run_tool(S7 "${ST}" status)
eq("a blob whose bytes changed with its source unchanged is BLOB-DRIFT (exit)" "${S7_EXIT}" 2)
eq("... (word)" "${S7_WORD}" "blob-drift")
class_list("${S7_OUT}" BLOB-DRIFT _drift)
eq("... and it is that blob" "${_drift}" "sky_vert.spv")

# A pending handoff that covers EVERYTHING does not excuse drift.
set(_all "")
foreach (_o IN LISTS TABLE_OUTS)
    string(APPEND _all "${_o} ")
endforeach()
write_handoff("${ST}" "2026-11-28-wave-test.md" pending "${_all}" "")
run_tool(S8 "${ST}" status)
eq("blob drift is never excused, even by a pending handoff that lists every job" "${S8_EXIT}" 2)
file(REMOVE "${ST}/docs/handoffs/shaders/2026-11-28-wave-test.md")
file(COPY "${WORK}/saved/sky_vert.spv" DESTINATION "${ST}/assets/shaders")
run_tool(S8b "${ST}" status)
eq("restoring the blob is clean again" "${S8b_EXIT}" 0)

# A deleted blob is drift as well.
file(REMOVE "${ST}/assets/shaders/sky_vert.spv")
run_tool(S8c "${ST}" status)
eq("a blob that is gone is BLOB-DRIFT" "${S8c_EXIT}" 2)
file(COPY "${WORK}/saved/sky_vert.spv" DESTINATION "${ST}/assets/shaders")

# ---------------------------------------------------------------------------------------------------------------------
# D. Handoffs: what a pending one excuses, and strict
# ---------------------------------------------------------------------------------------------------------------------

message("== D. handoffs and strict")
append_text("${ST}/assets/shaders/scene_ubo.glsl" "// batch\n")

write_handoff("${ST}" "2026-11-28-wave-test.md" pending "vert.spv frag.spv" "")
run_tool(H1 "${ST}" status)
eq("a pending handoff that lists two of the ${SCENE_UBO_COUNT} stale jobs leaves the other ${UBO_UNCOVERED_COUNT} uncovered (exit)" "${H1_EXIT}" 1)
class_list("${H1_OUT}" COVERED _covered)
eq("the two it lists are COVERED" "${_covered}" "frag.spv;vert.spv")
class_list("${H1_OUT}" STALE _stale)
list(LENGTH _stale _nStale)
eq("the other ${UBO_UNCOVERED_COUNT} are STALE" "${_nStale}" ${UBO_UNCOVERED_COUNT})

string(REPLACE ";" " " _uboText "${SCENE_UBO_JOBS}")
write_handoff("${ST}" "2026-11-28-wave-test.md" pending "${_uboText}" "")
run_tool(H2 "${ST}" status)
eq("a pending handoff that lists all ${SCENE_UBO_COUNT} stale jobs covers them (exit)" "${H2_EXIT}" 0)
eq("... (word)" "${H2_WORD}" "covered")
class_list("${H2_OUT}" COVERED _covered)
eq("... exactly those ${SCENE_UBO_COUNT}" "${_covered}" "${SCENE_UBO_JOBS}")

write_handoff("${ST}" "2026-11-28-wave-test.md" built "${_uboText}" "")
run_tool(H3 "${ST}" status)
eq("a handoff that is no longer pending (built) excuses nothing" "${H3_EXIT}" 1)

write_handoff("${ST}" "2026-11-28-wave-test.md" pending "${_uboText}" "sky_frag.spv")
run_tool(H4 "${ST}" status)
eq("a job a pending handoff says must NOT change is not excused by it, whatever else it lists" "${H4_EXIT}" 1)
class_list("${H4_OUT}" STALE _stale)
eq("... it is the one STALE job" "${_stale}" "sky_frag.spv")

# Two pending handoffs: a handoff's Must-not-change takes back ITS OWN Stale-jobs and nobody else's. (The bootstrap handoff
# lists every job as must-not-change while a wave is pending beside it: the wave's jobs are still the wave's.)
write_handoff("${ST}" "2026-11-28-wave-test.md" pending "${_uboText}" "")
write_handoff("${ST}" "2026-11-28-wave-bootstrap.md" pending "" "${_all}")
run_tool(H4b "${ST}" status)
eq("another pending handoff's Must-not-change does not cancel this one's Stale-jobs (exit)" "${H4b_EXIT}" 0)
class_list("${H4b_OUT}" COVERED _covered)
eq("... the ${SCENE_UBO_COUNT} stay COVERED" "${_covered}" "${SCENE_UBO_JOBS}")
write_handoff("${ST}" "2026-11-28-wave-test.md" pending "${_uboText}" "sky_frag.spv")
write_handoff("${ST}" "2026-11-28-wave-bootstrap.md" pending "sky_frag.spv" "")
run_tool(H4c "${ST}" status)
eq("a job one pending handoff forbids and another lists is covered by the other (exit)" "${H4c_EXIT}" 0)
class_list("${H4c_OUT}" COVERED _covered)
eq("... all ${SCENE_UBO_COUNT} COVERED" "${_covered}" "${SCENE_UBO_JOBS}")
file(REMOVE "${ST}/docs/handoffs/shaders/2026-11-28-wave-bootstrap.md")

# An output name with a dot and a hyphen in it is one name in a handoff's header, as it is in the lock and in -DSHADER_ONLY.
read_text("${ST}/cmake/ShaderJobs.cmake" _jobsBeforeName)
string(REPLACE "\n)" "\n    \"grid.frag|grid-extra.v2.spv|-DEXTRA\"\n)" _jobsNamed "${_jobsBeforeName}")
file(WRITE "${ST}/cmake/ShaderJobs.cmake" "${_jobsNamed}")
file(WRITE "${ST}/assets/shaders/grid-extra.v2.spv" "a blob\n")
write_handoff("${ST}" "2026-11-28-wave-test.md" pending "${_uboText} grid-extra.v2.spv" "")
run_tool(H4n "${ST}" status)
eq("a job named grid-extra.v2.spv, listed in a handoff, is COVERED (exit)" "${H4n_EXIT}" 0)
class_list("${H4n_OUT}" COVERED _coveredNamed)
list(FIND _coveredNamed "grid-extra.v2.spv" _namedAt)
ok("... as that whole name" "NOT _namedAt EQUAL -1")
file(WRITE "${ST}/cmake/ShaderJobs.cmake" "${_jobsBeforeName}")
file(REMOVE "${ST}/assets/shaders/grid-extra.v2.spv")

# A covered job's blob that is not what the lock says is said so: only the owner's PC writes a blob, whatever a handoff lists.
write_handoff("${ST}" "2026-11-28-wave-test.md" pending "${_uboText}" "")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy "${ST}/assets/shaders/vert.spv" "${WORK}/vert.spv.covered")
append_text("${ST}/assets/shaders/vert.spv" "x")
run_tool(H4d "${ST}" status)
has("a COVERED job whose blob changed too says so" "${H4d_OUT}" "the blob has changed too")
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy "${WORK}/vert.spv.covered" "${ST}/assets/shaders/vert.spv")
run_tool(H4e "${ST}" status)
hasnt("... and a COVERED job whose blob is the lock's does not" "${H4e_OUT}" "the blob has changed too")

write_handoff("${ST}" "2026-11-28-wave-test.md" pending "${_uboText}" "")
run_tool(H5 "${ST}" status "-DSHADER_STRICT=ON")
eq("STRICT excuses nothing: ${SCENE_UBO_COUNT} stale jobs fail it even with a pending handoff that lists them" "${H5_EXIT}" 1)
class_list("${H5_OUT}" STALE _stale)
eq("... as STALE, not COVERED" "${_stale}" "${SCENE_UBO_JOBS}")

file(WRITE "${ST}/assets/shaders/scene_ubo.glsl" "${_uboOriginal}")
run_tool(H6 "${ST}" status "-DSHADER_STRICT=ON")
eq("STRICT fails on any pending handoff, even with every job clean" "${H6_EXIT}" 1)
has("... and names the handoff" "${H6_OUT}" "2026-11-28-wave-test.md")

write_handoff("${ST}" "2026-11-28-wave-test.md" confirmed "" "")
run_tool(H7 "${ST}" status "-DSHADER_STRICT=ON")
eq("STRICT on a clean tree with only a confirmed handoff passes" "${H7_EXIT}" 0)

# The template is not a handoff, whatever its Status says.
file(WRITE "${ST}/docs/handoffs/shaders/TEMPLATE.md" "# Template\n\nStatus: pending\nStale-jobs: vert.spv\n\n## Outcome\n")
run_tool(H8 "${ST}" status "-DSHADER_STRICT=ON")
eq("TEMPLATE.md is not read as a handoff" "${H8_EXIT}" 0)

write_handoff("${ST}" "2026-11-28-wave-test.md" wibble "" "")
run_tool(H9 "${ST}" status)
eq("a handoff with a Status that is none of the four is a usage error" "${H9_EXIT}" 3)
file(REMOVE "${ST}/docs/handoffs/shaders/2026-11-28-wave-test.md")
file(REMOVE "${ST}/docs/handoffs/shaders/TEMPLATE.md")

# A lock gone, a lock for another SDK, a lock that is not one.
read_text("${ST}/assets/shaders/shaders.lock" _lockGood)
file(REMOVE "${ST}/assets/shaders/shaders.lock")
run_tool(L1 "${ST}" status)
eq("no lock file at all is a usage error, not 'no lock yet'" "${L1_EXIT}" 3)
string(REPLACE "# sdk: 1.4.357.0" "# sdk: 1.3.0.0" _lockOtherSdk "${_lockGood}")
file(WRITE "${ST}/assets/shaders/shaders.lock" "${_lockOtherSdk}")
run_tool(L2 "${ST}" status)
eq("a lock written under another SDK than the pin names is stale" "${L2_EXIT}" 1)
has("... and says so" "${L2_OUT}" "1.3.0.0")
file(WRITE "${ST}/assets/shaders/shaders.lock" "${_lockGood}\nvert.spv\tnot-a-digest\tnor-this\n")
run_tool(L3 "${ST}" status)
eq("a malformed lock row is a usage error" "${L3_EXIT}" 3)
file(WRITE "${ST}/assets/shaders/shaders.lock" "${_lockGood}")
run_tool(L4 "${ST}" status)
eq("the good lock back is clean" "${L4_EXIT}" 0)

# ---------------------------------------------------------------------------------------------------------------------
# E. A Windows checkout: CRLF everywhere
# ---------------------------------------------------------------------------------------------------------------------

message("== E. CRLF")
make_tree(cr)
set(CR "${cr_ROOT}")
# (Not file(COPY): it leaves a destination that is as new as the source alone, and make_tree has just written one.)
read_text("${ST}/assets/shaders/shaders.lock" _stLock)
file(WRITE "${CR}/assets/shaders/shaders.lock" "${_stLock}")
file(GLOB _crText "${CR}/assets/shaders/*.vert" "${CR}/assets/shaders/*.frag" "${CR}/assets/shaders/*.glsl"
                  "${CR}/assets/shaders/compiler.pin" "${CR}/assets/shaders/shaders.lock" "${CR}/cmake/ShaderJobs.cmake"
                  "${CR}/.github/workflows/ci.yml")
foreach (_f IN LISTS _crText)
    to_crlf("${_f}")
endforeach()
run_tool(C1 "${CR}" status)
eq("every GLSL source, the pin, the lock and the table with CRLF line endings: clean against the LF lock" "${C1_EXIT}" 0)
class_list("${C1_OUT}" CLEAN _clean)
list(LENGTH _clean _nClean)
eq("... all ${SHADER_JOB_COUNT} CLEAN" "${_nClean}" ${SHADER_JOB_COUNT})

append_text("${CR}/assets/shaders/scene_ubo.glsl" "// batch\r\n")
write_handoff("${CR}" "2026-11-28-wave-test.md" pending "${_uboText}" "")
to_crlf("${CR}/docs/handoffs/shaders/2026-11-28-wave-test.md")
run_tool(C2 "${CR}" status)
eq("a CRLF handoff covers the same ${SCENE_UBO_COUNT} jobs a LF one does" "${C2_EXIT}" 0)
class_list("${C2_OUT}" COVERED _covered)
eq("... exactly those ${SCENE_UBO_COUNT}" "${_covered}" "${SCENE_UBO_JOBS}")
run_tool(C3 "${CR}" consistency)
eq("consistency reads CRLF copies of the pin, the lock and ci.yml the same way" "${C3_EXIT}" 0)

# ---------------------------------------------------------------------------------------------------------------------
# F. Consistency: the pin against ci.yml, the lock's rows against the jobs
# ---------------------------------------------------------------------------------------------------------------------

message("== F. consistency")
make_tree(co)
set(CO "${co_ROOT}")
write_lock("${CO}")
run_tool(K1 "${CO}" consistency)
eq("the pin equals every SDK version in ci.yml and the lock's rows equal the jobs" "${K1_EXIT}" 0)
has("... and it counted ci.yml's places" "${K1_OUT}" "SDK version")

read_text("${CO}/.github/workflows/ci.yml" _ci)
string(REGEX MATCHALL "version: 1\\.4\\.357\\.0" _places "${_ci}")
list(LENGTH _places _nPlaces)
ok("ci.yml names the SDK version in at least one Install Vulkan SDK step (it is ${_nPlaces} today)" "${_nPlaces}")
# Change ONE of them, the first.
string(FIND "${_ci}" "version: 1.4.357.0" _at)
string(LENGTH "version: 1.4.357.0" _len)
math(EXPR _afterAt "${_at}+${_len}")
string(SUBSTRING "${_ci}" 0 ${_at} _head)
string(SUBSTRING "${_ci}" ${_afterAt} -1 _tail)
file(WRITE "${CO}/.github/workflows/ci.yml" "${_head}version: 1.4.358.0${_tail}")
run_tool(K2 "${CO}" consistency)
eq("ONE of ci.yml's SDK versions changed fails consistency" "${K2_EXIT}" 1)
has("... naming 1.4.358.0" "${K2_OUT}" "1.4.358.0")
file(WRITE "${CO}/.github/workflows/ci.yml" "${_ci}")

# A version in an unrelated step is not the SDK's.
file(WRITE "${CO}/.github/workflows/ci.yml" "${_ci}\n      - name: Something else\n        with:\n          version: 9.9.9\n")
run_tool(K2b "${CO}" consistency)
eq("a version: line under another step is not read as the SDK's" "${K2b_EXIT}" 0)
file(WRITE "${CO}/.github/workflows/ci.yml" "${_ci}")

# A shell continuation (a line ending in a backslash) is ordinary in ci.yml, and a CMake list would read `\;` as an escaped
# separator: the step header on the line after one must still be seen, or the pin is compared with fewer steps than there are.
string(REGEX MATCHALL "- name: Install Vulkan SDK" _headers "${_ci}")
list(LENGTH _headers _nHeaders)
set(_ciContinued "${_ci}\n      - name: A step with a continued command\n        run: |\n          echo one \\\n            two \\\n")
string(APPEND _ciContinued "      - name: Install Vulkan SDK (after a continuation)\n        with:\n          version: 1.4.357.0\n")
file(WRITE "${CO}/.github/workflows/ci.yml" "${_ciContinued}")
run_tool(K2d "${CO}" consistency)
eq("an Install Vulkan SDK step after a line ending in a backslash is still a step (exit)" "${K2d_EXIT}" 0)
math(EXPR _nHeadersPlus "${_nHeaders}+1")
has("... counted: one more step than ci.yml has without it" "${K2d_OUT}" "${_nHeadersPlus} Install Vulkan SDK steps")
file(WRITE "${CO}/.github/workflows/ci.yml" "${_ci}")

# A ci.yml that names no SDK at all is not "consistent": nothing was compared.
file(WRITE "${CO}/.github/workflows/ci.yml" "name: nothing\n")
run_tool(K2c "${CO}" consistency)
eq("a ci.yml with no Install Vulkan SDK step fails: nothing was compared" "${K2c_EXIT}" 1)
file(WRITE "${CO}/.github/workflows/ci.yml" "${_ci}")

# The lock's rows against the jobs.
read_text("${CO}/assets/shaders/shaders.lock" _lockFull)
string(REGEX REPLACE "(^|\n)grid_frag\\.spv\t[^\n]*" "" _lockMinusRow "${_lockFull}")
file(WRITE "${CO}/assets/shaders/shaders.lock" "${_lockMinusRow}")
run_tool(K3 "${CO}" consistency)
eq("a populated lock with a job's row removed fails consistency" "${K3_EXIT}" 1)
has("... naming the job" "${K3_OUT}" "grid_frag.spv")
file(WRITE "${CO}/assets/shaders/shaders.lock" "${_lockFull}")

# Trailing blank lines are not a row.
file(WRITE "${CO}/assets/shaders/shaders.lock" "${_lockFull}\n")
run_tool(K3b "${CO}" consistency)
eq("trailing blank lines in the lock are not a row" "${K3b_EXIT}" 0)
file(WRITE "${CO}/assets/shaders/shaders.lock" "${_lockFull}")

# A lock with its rows in another order is not the jobs' list either (one writer, one order): swap two rows.
string(REGEX MATCH "(^|\n)(vert\\.spv\t[^\n]*)\n(frag\\.spv\t[^\n]*)\n" _twoRows "${_lockFull}")
set(_rowVert "${CMAKE_MATCH_2}")
set(_rowFrag "${CMAKE_MATCH_3}")
ok("the test found the lock's first two rows (vert.spv, frag.spv)" "_rowVert AND _rowFrag")
string(REPLACE "${_rowVert}\n${_rowFrag}\n" "${_rowFrag}\n${_rowVert}\n" _lockSwapped "${_lockFull}")
if ("${_lockSwapped}" STREQUAL "${_lockFull}")
    st_count("the test swapped two rows" FALSE "nothing changed")
endif()
file(WRITE "${CO}/assets/shaders/shaders.lock" "${_lockSwapped}")
run_tool(K3c "${CO}" consistency)
eq("a lock with two rows swapped fails consistency" "${K3c_EXIT}" 1)
has("... saying the rows are not in the table's order" "${K3c_OUT}" "not in the table's order")
file(WRITE "${CO}/assets/shaders/shaders.lock" "${_lockFull}")

# A lock written under another SDK than the pin names.
string(REPLACE "# sdk: 1.4.357.0" "# sdk: 1.3.0.0" _lockOtherSdkC "${_lockFull}")
ok("the test changed the lock's sdk line" "NOT \"${_lockOtherSdkC}\" STREQUAL \"${_lockFull}\"")
file(WRITE "${CO}/assets/shaders/shaders.lock" "${_lockOtherSdkC}")
run_tool(K3d "${CO}" consistency)
eq("a lock written under another SDK than the pin fails consistency" "${K3d_EXIT}" 1)
has("... naming that SDK" "${K3d_OUT}" "1.3.0.0")
file(WRITE "${CO}/assets/shaders/shaders.lock" "${_lockFull}")

# The placeholder (no rows) is consistent, and a missing pin is not.
file(WRITE "${CO}/assets/shaders/shaders.lock" "# placeholder: no rows yet\n")
run_tool(K4 "${CO}" consistency)
eq("the placeholder lock (no rows) is consistent" "${K4_EXIT}" 0)
file(WRITE "${CO}/assets/shaders/shaders.lock" "${_lockFull}")
file(REMOVE "${CO}/assets/shaders/compiler.pin")
run_tool(K5 "${CO}" consistency)
eq("no pin file is a usage error" "${K5_EXIT}" 3)
file(WRITE "${CO}/assets/shaders/compiler.pin" "shaderc v2026.3\n")
run_tool(K6 "${CO}" consistency)
eq("a pin file without its sdk line is a usage error" "${K6_EXIT}" 3)

# ---------------------------------------------------------------------------------------------------------------------
# H. The Shaders target's guard (cmake/ShaderPin.cmake: supersonic_shader_guard), which CMakeLists.txt calls at configure
# ---------------------------------------------------------------------------------------------------------------------

# A plain function, so it is called here directly with the tree's shader folder: no configure is needed. This is the one
# change of the F3 card a game's build could notice (the Shaders target no longer writes a compiler's bytes into the source
# tree unless that compiler is the pin), and the lock gets rows at the owner's first sitting: until then the guard is OFF.
message("== H. the Shaders target's guard")
include("${ENGINE_DIR}/cmake/ShaderPin.cmake")

# guard_check(<name> <tree> <compiler> <into source> <expected out dir: shaders|scratch> <words the note must hold...>)
function(guard_check name tree compiler intoSource where)
    supersonic_shader_guard("${compiler}" "${tree}/assets/shaders" "${tree}/shader-scratch" "${intoSource}" _outDir _note)
    if ("${where}" STREQUAL "shaders")
        eq("guard: ${name}: the target writes into assets/shaders" "${_outDir}" "${tree}/assets/shaders")
    else()
        eq("guard: ${name}: the target writes into the scratch folder" "${_outDir}" "${tree}/shader-scratch")
    endif()
    foreach (_word IN LISTS ARGN)
        has("guard: ${name}: the note says '${_word}'" "${_note}" "${_word}")
    endforeach()
endfunction()

make_tree(gd)
set(GD "${gd_ROOT}")
guard_check("a placeholder lock (no rows) switches it off, whatever the compiler" "${GD}" "/no/such/glslangValidator" OFF shaders
            "guard: off" "no rows yet")
write_lock("${GD}")
eq("the guard tree's lock has rows" "${WRITE_LOCK_ROWS}" ${SHADER_JOB_COUNT})
guard_check("glslangValidator is never the pin" "${GD}" "/no/such/glslangValidator.exe" OFF scratch
            "NOT the pin" "glslangValidator" "shader-scratch")
guard_check("... unless SUPERSONIC_SHADERS_INTO_SOURCE asks for the old behaviour" "${GD}" "/no/such/glslangValidator.exe" ON shaders
            "NOT the pin" "SUPERSONIC_SHADERS_INTO_SOURCE=ON")
guard_check("a compiler that does not answer --version is not the pin" "${GD}" "/no/such/glslc" OFF scratch
            "NOT the pin" "did not answer")
read_text("${GD}/assets/shaders/compiler.pin" _pinGood)
file(WRITE "${GD}/assets/shaders/compiler.pin" "sdk 1.4.357.0\n")
guard_check("a pin file without its shaderc line switches it off" "${GD}" "/no/such/glslc" OFF shaders "guard: off" "compiler.pin")
file(REMOVE "${GD}/assets/shaders/compiler.pin")
guard_check("no pin file switches it off" "${GD}" "/no/such/glslc" OFF shaders "guard: off" "no assets/shaders/compiler.pin")
file(WRITE "${GD}/assets/shaders/compiler.pin" "${_pinGood}")

# ---------------------------------------------------------------------------------------------------------------------
# G. The commands that run a compiler, against a stand-in for glslc
# ---------------------------------------------------------------------------------------------------------------------

message("== G. verify, build, lock, scratch (a fake glslc)")
if (NOT FAKE_GLSLC)
    not_run("the compiler legs (verify, build, lock, scratch, plan against git): no -DFAKE_GLSLC given")
elseif (NOT EXISTS "${FAKE_GLSLC}")
    # ctest passes the stand-in's own path, so a path that is not there means the target was not built: a failure, as a
    # missing test executable is, and not a smaller test that reports Passed.
    st_count("the stand-in compiler -DFAKE_GLSLC names exists" FALSE
             "${FAKE_GLSLC} does not exist: build the shaderlock_fake_glslc target (a build of a subset of the targets leaves it out)")
else()
    make_tree(fk)
    set(FK "${fk_ROOT}")
    set(LOG "${WORK}/fake-compiles.log")
    set(ENV{FAKE_GLSLC_LOG} "${LOG}")
    set(PINNED "-DSHADER_COMPILER=${FAKE_GLSLC}")

    # The guard against a compiler that answers --version: the pin, a version that is not, and a prefix of the pin's.
    guard_check("a compiler that is the pin writes into assets/shaders" "${GD}" "${FAKE_GLSLC}" OFF shaders "is the pin")
    set(ENV{FAKE_GLSLC_VERSION} "shaderc v2023.8 v2023.8")
    guard_check("a glslc of another version is not the pin: it writes into the scratch folder" "${GD}" "${FAKE_GLSLC}" OFF scratch
                "NOT the pin" "shaderc v2023.8" "shader-scratch")
    guard_check("... and goes into assets/shaders anyway under SUPERSONIC_SHADERS_INTO_SOURCE" "${GD}" "${FAKE_GLSLC}" ON shaders
                "NOT the pin" "SUPERSONIC_SHADERS_INTO_SOURCE=ON")
    set(ENV{FAKE_GLSLC_VERSION} "shaderc v2026.30 v2026.30")
    guard_check("v2026.30 is not the pin v2026.3 (a prefix of the string is not the version)" "${GD}" "${FAKE_GLSLC}" OFF scratch
                "NOT the pin")
    unset(ENV{FAKE_GLSLC_VERSION})

    # The committed blobs are real SPIR-V and the fake writes something else: every job differs.
    run_tool(V1 "${FK}" verify "${PINNED}")
    eq("verify against blobs the compiler did not make: every job differs (exit 1)" "${V1_EXIT}" 1)
    has("... and counts them" "${V1_OUT}" "0 of ${SHADER_JOB_COUNT} identical")

    # build -DSHADER_ALL=ON writes every job; verify then finds all of them identical.
    run_tool(B1 "${FK}" build "${PINNED}" "-DSHADER_ALL=ON")
    eq("build with SHADER_ALL=ON (exit)" "${B1_EXIT}" 0)
    class_list("${B1_OUT}" REWROTE _rewrote)
    list(LENGTH _rewrote _nRewrote)
    eq("... rewrites all ${SHADER_JOB_COUNT} blobs" "${_nRewrote}" ${SHADER_JOB_COUNT})
    run_tool(V2 "${FK}" verify "${PINNED}")
    eq("verify after that (exit)" "${V2_EXIT}" 0)
    has("... says ${SHADER_JOB_COUNT} of ${SHADER_JOB_COUNT} identical" "${V2_OUT}" "${SHADER_JOB_COUNT} of ${SHADER_JOB_COUNT} identical")

    # lock: writes the rows from the tree the pinned compiler just made, with the compiler's own version text.
    run_tool(LK1 "${FK}" lock "${PINNED}")
    eq("lock with the pinned compiler (exit)" "${LK1_EXIT}" 0)
    read_text("${FK}/assets/shaders/shaders.lock" _fkLock)
    has("the lock header carries the compiler's --version text" "${_fkLock}" "# compiler: shaderc v2026.3 v2026.3")
    has("... and the SDK" "${_fkLock}" "# sdk: 1.4.357.0")
    string(REGEX MATCHALL "(^|\n)[A-Za-z0-9_.-]+\\.spv\t" _fkRows "${_fkLock}")
    list(LENGTH _fkRows _nFkRows)
    eq("... and ${SHADER_JOB_COUNT} rows" "${_nFkRows}" ${SHADER_JOB_COUNT})
    run_tool(LK2 "${FK}" status)
    eq("status after lock is clean" "${LK2_EXIT}" 0)
    run_tool(LK3 "${FK}" consistency)
    eq("consistency after lock is clean" "${LK3_EXIT}" 0)

    # An edit to the include, then build: ONLY the stale jobs are compiled and rewritten, and the others
    # keep their bytes and their modification times.
    foreach (_o IN LISTS TABLE_OUTS)
        file(SHA256 "${FK}/assets/shaders/${_o}" _before_${_o})
        file(TIMESTAMP "${FK}/assets/shaders/${_o}" _time_${_o} "%Y-%m-%dT%H:%M:%S")
    endforeach()
    append_text("${FK}/assets/shaders/scene_ubo.glsl" "// a change the compiler can see\n")
    run_tool(B2s "${FK}" status)
    eq("after the include edit, status lists ${SCENE_UBO_COUNT} STALE" "${B2s_EXIT}" 1)
    file(REMOVE "${LOG}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1.2)
    run_tool(B2 "${FK}" build "${PINNED}")
    eq("build (exit)" "${B2_EXIT}" 0)
    class_list("${B2_OUT}" REWROTE _rewrote)
    eq("build rewrote exactly the ${SCENE_UBO_COUNT} stale jobs" "${_rewrote}" "${SCENE_UBO_JOBS}")
    file(READ "${LOG}" _compiled)
    string(REGEX MATCHALL "[A-Za-z0-9_.-]+\\.spv" _compiledList "${_compiled}")
    list(SORT _compiledList)
    eq("... and the compiler was run for those ${SCENE_UBO_COUNT} and no others" "${_compiledList}" "${SCENE_UBO_JOBS}")
    set(_kept TRUE)
    set(_keptDetail "")
    foreach (_o IN LISTS TABLE_OUTS)
        list(FIND SCENE_UBO_JOBS "${_o}" _isStale)
        file(SHA256 "${FK}/assets/shaders/${_o}" _after)
        file(TIMESTAMP "${FK}/assets/shaders/${_o}" _timeAfter "%Y-%m-%dT%H:%M:%S")
        if (_isStale EQUAL -1)
            if (NOT "${_after}" STREQUAL "${_before_${_o}}" OR NOT "${_timeAfter}" STREQUAL "${_time_${_o}}")
                set(_kept FALSE)
                string(APPEND _keptDetail " ${_o}")
            endif()
        else()
            if ("${_after}" STREQUAL "${_before_${_o}}")
                set(_kept FALSE)
                string(APPEND _keptDetail " ${_o}(unchanged bytes for a stale job)")
            endif()
        endif()
    endforeach()
    if (_kept)
        st_count("the ${OTHER_JOB_COUNT} untouched blobs keep their bytes AND their modification time; the ${SCENE_UBO_COUNT} stale ones changed"
                 TRUE "")
    else()
        st_count("the ${OTHER_JOB_COUNT} untouched blobs keep their bytes AND their modification time; the ${SCENE_UBO_COUNT} stale ones changed"
                 FALSE "wrong:${_keptDetail}")
    endif()
    run_tool(B2t "${FK}" status)
    eq("build does not touch the lock: the ${SCENE_UBO_COUNT} are still STALE until it is re-locked" "${B2t_EXIT}" 1)
    run_tool(LK4 "${FK}" lock "${PINNED}")
    run_tool(LK5 "${FK}" status)
    eq("lock again: clean" "${LK5_EXIT}" 0)
    # A job that is stale and whose bytes do not change (an argument the compiler does not act on, the way a comment-only
    # edit would be): build compiles it, finds the same bytes and does NOT rewrite the blob, whose time stays what it was.
    read_text("${FK}/cmake/ShaderJobs.cmake" _fkJobs)
    string(REPLACE "\"shader.vert|vert.spv|\"" "\"shader.vert|vert.spv|-I.\"" _fkJobsArgs "${_fkJobs}")
    file(WRITE "${FK}/cmake/ShaderJobs.cmake" "${_fkJobsArgs}")
    run_tool(N1 "${FK}" status)
    class_list("${N1_OUT}" STALE _stale)
    eq("an argument added to a job makes it STALE" "${_stale}" "vert.spv")
    file(SHA256 "${FK}/assets/shaders/vert.spv" _vertBefore)
    file(TIMESTAMP "${FK}/assets/shaders/vert.spv" _vertTimeBefore "%Y-%m-%dT%H:%M:%S")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1.2)
    run_tool(N2 "${FK}" build "${PINNED}")
    eq("build of a stale job whose bytes do not change (exit)" "${N2_EXIT}" 0)
    class_list("${N2_OUT}" UNCHANGED _unchanged)
    eq("... says it compiled to the bytes already there" "${_unchanged}" "vert.spv")
    class_list("${N2_OUT}" REWROTE _rewrote)
    eq("... and rewrote nothing" "${_rewrote}" "")
    file(SHA256 "${FK}/assets/shaders/vert.spv" _vertAfter)
    file(TIMESTAMP "${FK}/assets/shaders/vert.spv" _vertTimeAfter "%Y-%m-%dT%H:%M:%S")
    eq("... the blob keeps its bytes" "${_vertAfter}" "${_vertBefore}")
    eq("... and its modification time" "${_vertTimeAfter}" "${_vertTimeBefore}")
    run_tool(N3 "${FK}" lock "${PINNED}")
    run_tool(N4 "${FK}" status)
    eq("lock records the new input digest: clean" "${N4_EXIT}" 0)

    # Nothing stale: a build does nothing.
    file(REMOVE "${LOG}")
    run_tool(B3 "${FK}" build "${PINNED}")
    eq("build with nothing stale (exit)" "${B3_EXIT}" 0)
    class_list("${B3_OUT}" REWROTE _rewrote)
    eq("... rewrites nothing" "${_rewrote}" "")
    if (EXISTS "${LOG}")
        st_count("... and does not even run the compiler (log absent)" FALSE "the log exists: the compiler ran")
    else()
        st_count("... and does not even run the compiler (log absent)" TRUE "")
    endif()

    # A compiler that is not the pin: verify, build and lock refuse it, saying so.
    set(ENV{FAKE_GLSLC_VERSION} "shaderc v2023.8 v2023.8\nspirv-tools v2023.6\nglslang 14\nTarget: SPIR-V 1.0")
    run_tool(U1 "${FK}" verify "${PINNED}")
    eq("verify with a compiler that is not the pin is refused (exit 3)" "${U1_EXIT}" 3)
    has("... with the words 'not the pin'" "${U1_OUT}" "not the pin")
    run_tool(U2 "${FK}" build "${PINNED}" "-DSHADER_ALL=ON")
    eq("build with a compiler that is not the pin is refused" "${U2_EXIT}" 3)
    run_tool(U3 "${FK}" lock "${PINNED}")
    eq("lock with a compiler that is not the pin is refused" "${U3_EXIT}" 3)
    run_tool(U4 "${FK}" verify "${PINNED}" "-DSHADER_ANY_COMPILER=ON")
    eq("verify -DSHADER_ANY_COMPILER=ON (a deliberate look) runs" "${U4_EXIT}" 0)
    has("... and still says it was not the pin" "${U4_OUT}" "not the pin")
    run_tool(U5 "${FK}" build "${PINNED}" "-DSHADER_ANY_COMPILER=ON" "-DSHADER_ALL=ON")
    eq("build is not offered the way out: it still refuses an unpinned compiler" "${U5_EXIT}" 3)
    run_tool(U6 "${FK}" status)
    eq("nothing the refused commands did touched the tree: status still clean" "${U6_EXIT}" 0)
    # A pin the compiler does not equal by a digit: v2026.30 is not v2026.3.
    set(ENV{FAKE_GLSLC_VERSION} "shaderc v2026.30 v2026.30")
    run_tool(U7 "${FK}" verify "${PINNED}")
    eq("v2026.30 is not the pin v2026.3 (a prefix of the string is not the version)" "${U7_EXIT}" 3)
    # CRLF in the compiler's output, as a Windows capture may have it, still matches.
    set(ENV{FAKE_GLSLC_VERSION} "shaderc v2026.3 v2026.3\r\nspirv-tools x\r\n")
    run_tool(U8 "${FK}" verify "${PINNED}")
    eq("a --version with CRLF line endings still matches the pin" "${U8_EXIT}" 0)
    unset(ENV{FAKE_GLSLC_VERSION})

    # A compile that fails leaves the blob it was going to replace exactly as it was.
    file(SHA256 "${FK}/assets/shaders/grid_frag.spv" _gridBefore)
    append_text("${FK}/assets/shaders/grid.frag" "#error broken\n")
    run_tool(F1 "${FK}" build "${PINNED}")
    eq("build with one job that does not compile (exit)" "${F1_EXIT}" 1)
    has("... names the job" "${F1_OUT}" "grid_frag.spv")
    file(SHA256 "${FK}/assets/shaders/grid_frag.spv" _gridAfter)
    eq("... and the old blob is untouched" "${_gridAfter}" "${_gridBefore}")
    run_tool(F2 "${FK}" verify "${PINNED}")
    eq("verify with a job that does not compile fails" "${F2_EXIT}" 1)
    read_text("${REAL_SHADERS}/grid.frag" _gridOriginal)
    file(WRITE "${FK}/assets/shaders/grid.frag" "${_gridOriginal}")

    # A drifted blob: build repairs it (the pinned compiler is the authority), and says it did.
    append_text("${FK}/assets/shaders/sky_frag.spv" "drift")
    run_tool(D1 "${FK}" status)
    eq("a blob edited by hand is BLOB-DRIFT" "${D1_EXIT}" 2)
    run_tool(D2 "${FK}" build "${PINNED}")
    class_list("${D2_OUT}" REWROTE _rewrote)
    eq("build rewrites a drifted blob from its source" "${_rewrote}" "sky_frag.spv")
    run_tool(D3 "${FK}" status)
    eq("... and status is clean again" "${D3_EXIT}" 0)

    # A work folder that is the tree's own assets/shaders is refused, by the direct name and by a longer way round: the compiler
    # would write over the committed blobs there, and verify would compare each with itself.
    set(_swBefore "")
    foreach (_o IN LISTS TABLE_OUTS)
        file(SHA256 "${FK}/assets/shaders/${_o}" _h)
        list(APPEND _swBefore "${_h}")
    endforeach()
    set(ENV{FAKE_GLSLC_VERSION} "shaderc v2023.8 v2023.8")
    foreach (_way "${FK}/assets/shaders" "${FK}/cmake/../assets/shaders" "${FK}/assets/shaders/not-yet-there")
        run_tool(SW "${FK}" verify "${PINNED}" "-DSHADER_ANY_COMPILER=ON" "-DSHADER_WORK=${_way}")
        eq("verify with SHADER_WORK=${_way} is a usage error" "${SW_EXIT}" 3)
        has("... and says why" "${SW_OUT}" "assets/shaders")
    endforeach()
    unset(ENV{FAKE_GLSLC_VERSION})
    set(_swAfter "")
    foreach (_o IN LISTS TABLE_OUTS)
        file(SHA256 "${FK}/assets/shaders/${_o}" _h)
        list(APPEND _swAfter "${_h}")
    endforeach()
    eq("... and no committed blob was written over" "${_swAfter}" "${_swBefore}")

    # scratch: any compiler, outside the tree.
    set(ENV{FAKE_GLSLC_VERSION} "shaderc v2023.8 v2023.8")
    set(SCR "${WORK}/scratch-run")
    file(REMOVE_RECURSE "${SCR}")
    foreach (_o IN LISTS TABLE_OUTS)
        file(SHA256 "${FK}/assets/shaders/${_o}" _tree_${_o})
    endforeach()
    run_tool(SC1 "${FK}" scratch "${PINNED}" "-DSHADER_OUT=${SCR}")
    eq("scratch with a compiler that is not the pin (exit)" "${SC1_EXIT}" 0)
    file(GLOB _scratchBlobs "${SCR}/assets/shaders/*.spv")
    list(LENGTH _scratchBlobs _nScratch)
    eq("... writes ${SHADER_JOB_COUNT} blobs into <out>/assets/shaders" "${_nScratch}" ${SHADER_JOB_COUNT})
    exists("... and a banner that says what the folder is" "${SCR}/assets/shaders/SCRATCH-never-commit.txt")
    exists("... and the other assets are there to run against" "${SCR}/assets/scenes/x.scene")
    set(_same TRUE)
    foreach (_o IN LISTS TABLE_OUTS)
        file(SHA256 "${FK}/assets/shaders/${_o}" _now)
        if (NOT "${_now}" STREQUAL "${_tree_${_o}}")
            set(_same FALSE)
        endif()
    endforeach()
    ok("scratch changed no blob in the tree" "${_same}")
    run_tool(SC2 "${FK}" scratch "${PINNED}" "-DSHADER_OUT=${FK}/assets/shaders/out")
    eq("scratch refuses an output folder inside the tree's own assets/shaders" "${SC2_EXIT}" 3)

    # The run folder is <out>/assets/shaders, so what has to stay clear of the tree's assets/shaders is THAT folder, wherever
    # it really is: --out <the tree's own root> makes it the committed blobs' own folder, and a compiler that is not the pin
    # would write its bytes over them (the failure the whole pin exists to prevent). Each case below must be refused and must
    # leave every blob as it was.
    function(blob_digest_of tree outVar)
        set(_all "")
        foreach (_o IN LISTS TABLE_OUTS)
            file(SHA256 "${tree}/assets/shaders/${_o}" _d)
            string(APPEND _all "${_o}=${_d};")
        endforeach()
        string(SHA256 _combined "${_all}")
        set(${outVar} "${_combined}" PARENT_SCOPE)
    endfunction()
    function(scratch_refused name outArg)
        set(_tree "${FK}")
        if (ARGC GREATER 2)
            set(_tree "${ARGV2}")
        endif()
        blob_digest_of("${FK}" _before)
        run_tool(SCR_X "${_tree}" scratch "${PINNED}" "-DSHADER_OUT=${outArg}")
        set(SCR_X_OUT "${SCR_X_OUT}" PARENT_SCOPE)
        eq("scratch --out ${name} is refused (exit)" "${SCR_X_EXIT}" 3)
        blob_digest_of("${FK}" _after)
        eq("... and no blob of the tree changed" "${_after}" "${_before}")
        if (EXISTS "${FK}/assets/shaders/SCRATCH-never-commit.txt")
            st_count("... and no banner was written into the tree" FALSE "${FK}/assets/shaders/SCRATCH-never-commit.txt exists")
            file(REMOVE "${FK}/assets/shaders/SCRATCH-never-commit.txt")
        else()
            st_count("... and no banner was written into the tree" TRUE "")
        endif()
    endfunction()
    # The stand-in writes the same bytes the tree's blobs already have (it made them above), so an overwrite would change
    # nothing a digest could see: mark one blob, and an overwrite is then an unmistakable change.
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy "${FK}/assets/shaders/vert.spv" "${WORK}/vert.spv.saved")
    append_text("${FK}/assets/shaders/vert.spv" "MARKED-BY-THE-TEST")
    scratch_refused("the tree's own root" "${FK}")
    scratch_refused("the tree's own root, spelled with a .." "${FK}/assets/..")
    # Aliases that only a resolved path sees through (a symlink needs no privilege on Linux and macOS; on Windows it may not
    # be possible, and the cases then say they were not run). Every one of them with a realpath that follows no link, as
    # CMake's does on Windows (LEXICAL_WRAPPER): the guard must not be leaning on it.
    set(SIMULATE_LEXICAL_REALPATH ON)
    set(_aliasRoot "${WORK}/alias-of-tree")
    file(REMOVE_RECURSE "${_aliasRoot}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E create_symlink "${FK}" "${_aliasRoot}" RESULT_VARIABLE _linkRc
        OUTPUT_QUIET ERROR_QUIET)
    if (_linkRc EQUAL 0 AND EXISTS "${_aliasRoot}/assets")
        scratch_refused("a symlink to the tree's root" "${_aliasRoot}")
    else()
        not_run("scratch --out through a symlink to the tree: this machine cannot make a symlink")
    endif()
    set(_aliasAssets "${WORK}/alias-assets")
    file(REMOVE_RECURSE "${_aliasAssets}")
    file(MAKE_DIRECTORY "${_aliasAssets}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E create_symlink "${FK}/assets" "${_aliasAssets}/assets" RESULT_VARIABLE _linkRc2
        OUTPUT_QUIET ERROR_QUIET)
    if (_linkRc2 EQUAL 0 AND EXISTS "${_aliasAssets}/assets/shaders")
        scratch_refused("a folder whose assets is a symlink to the tree's assets" "${_aliasAssets}")
    else()
        not_run("scratch --out with assets linked to the tree's: this machine cannot make a symlink")
    endif()
    set(_aliasShaders "${WORK}/alias-shaders")
    file(REMOVE_RECURSE "${_aliasShaders}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E create_symlink "${FK}/assets/shaders" "${_aliasShaders}" RESULT_VARIABLE _linkRc3
        OUTPUT_QUIET ERROR_QUIET)
    if (_linkRc3 EQUAL 0 AND EXISTS "${_aliasShaders}/vert.spv")
        scratch_refused("a folder inside a symlink to the tree's assets/shaders" "${_aliasShaders}/out")
    else()
        not_run("scratch --out inside a symlink to the tree's shaders: this machine cannot make a symlink")
    endif()
    # The other shapes a link can take on the way: a chain, a link in the middle of a path whose last folders do not exist,
    # a link to a folder that does not exist yet, the tree itself reached through a link, and a loop.
    set(_shapes "${WORK}/alias-shapes")
    file(REMOVE_RECURSE "${_shapes}")
    file(MAKE_DIRECTORY "${_shapes}")
    make_link("${FK}" "${_shapes}/first" _first)
    make_link("${_shapes}/first" "${_shapes}/second" _second)
    make_link("${FK}/assets" "${_shapes}/mid" _mid)
    make_link("${FK}/assets/shaders/not-made-yet" "${_shapes}/dangling" _dangling)
    make_link("${_shapes}/loop-b" "${_shapes}/loop-a" _loopA)
    make_link("${_shapes}/loop-a" "${_shapes}/loop-b" _loopB)
    if (_first AND _second AND _mid AND _dangling AND _loopA AND _loopB)
        scratch_refused("a link to a link to the tree's root" "${_shapes}/second")
        scratch_refused("a path with a link in the middle and folders that do not exist yet" "${_shapes}/mid/shaders/new/run")
        scratch_refused("a link to a folder of the tree's shaders that does not exist yet" "${_shapes}/dangling")
        scratch_refused("the tree's own root, when the tree is reached through a link" "${FK}" "${_shapes}/first")
        scratch_refused("a path through a loop of links" "${_shapes}/loop-a/run")
        has("... and it says it cannot tell where that leads" "${SCR_X_OUT}" "cannot tell where")
    else()
        not_run("scratch --out through chained, dangling and looping links: this machine cannot make a symlink")
    endif()
    # Relative targets (POSIX only: CMake makes every link's target absolute on Windows). The second goes through another
    # link and then `..`, which is the parent of where that link leads and not of where it is.
    if (NOT CMAKE_HOST_WIN32)
        make_link("fk" "${WORK}/alias-relative" _rel)
        make_link("../fk/assets/scenes" "${_shapes}/hop" _hop)
        make_link("hop/../shaders" "${_shapes}/through-hop" _through)
        ok("the relative links were made" "_rel AND _hop AND _through")
        scratch_refused("a relative link to the tree's root" "${WORK}/alias-relative")
        scratch_refused("a relative link that goes through another link and then .." "${_shapes}/through-hop")
    endif()
    # A junction (mklink /J) needs no privilege on Windows, so this runs there with or without Developer Mode. `rmdir`
    # removes the junction and never what it leads to.
    if (CMAKE_HOST_WIN32)
        file(TO_NATIVE_PATH "${_shapes}/junction" _junction)
        file(TO_NATIVE_PATH "${FK}" _junctionTarget)
        execute_process(COMMAND cmd /c mklink /J "${_junction}" "${_junctionTarget}" RESULT_VARIABLE _junctionRc
            OUTPUT_QUIET ERROR_QUIET)
        if (_junctionRc EQUAL 0)
            scratch_refused("a junction to the tree's root" "${_shapes}/junction")
            execute_process(COMMAND cmd /c rmdir "${_junction}" OUTPUT_QUIET ERROR_QUIET)
        else()
            not_run("scratch --out through a junction: mklink /J failed")
        endif()
        string(TOUPPER "${FK}" _capitals)
        scratch_refused("the tree's root in capitals" "${_capitals}")
        scratch_refused("the tree's root with a period after it" "${FK}.")
    endif()
    set(SIMULATE_LEXICAL_REALPATH OFF)
    # Neighbours that are NOT the tree's shaders folder stay allowed: the tree's root inside a build folder, and the tree's
    # assets/ itself would put the run folder at assets/assets/shaders, which is no blob (and only dirties the tree).
    run_tool(SC2b "${FK}" scratch "${PINNED}" "-DSHADER_OUT=${FK}/build-scratch")
    eq("scratch --out a folder under the tree's root (not under assets/shaders) is allowed" "${SC2b_EXIT}" 0)
    file(REMOVE_RECURSE "${FK}/build-scratch")
    file(MAKE_DIRECTORY "${WORK}/elsewhere")
    make_link("${WORK}/elsewhere" "${WORK}/alias-elsewhere" _elsewhere)
    if (_elsewhere)
        run_tool(SC2c "${FK}" scratch "${PINNED}" "-DSHADER_OUT=${WORK}/alias-elsewhere/run")
        eq("scratch --out through a link that leads nowhere near the tree is allowed" "${SC2c_EXIT}" 0)
        exists("... and writes where the link leads" "${WORK}/elsewhere/run/assets/shaders/SCRATCH-never-commit.txt")
    else()
        not_run("scratch --out through a link outside the tree: this machine cannot make a symlink")
    endif()
    # Another checkout's assets/shaders holds committed blobs as much as this one's: neither --out nor SHADER_WORK may write there.
    make_tree(other)
    blob_digest_of("${other_ROOT}" _otherBefore)
    run_tool(SC2d "${FK}" scratch "${PINNED}" "-DSHADER_OUT=${other_ROOT}")
    eq("scratch --out another checkout's root is refused (exit)" "${SC2d_EXIT}" 3)
    run_tool(SC2e "${FK}" verify "${PINNED}" "-DSHADER_ANY_COMPILER=ON" "-DSHADER_WORK=${other_ROOT}/assets/shaders")
    eq("verify with SHADER_WORK=another checkout's assets/shaders is a usage error" "${SC2e_EXIT}" 3)
    blob_digest_of("${other_ROOT}" _otherAfter)
    eq("... and no blob of the other checkout changed" "${_otherAfter}" "${_otherBefore}")
    # The lowercasing the tool does on Windows and macOS is for comparing names. The blobs are still looked for under the
    # spelling on disk, or a volume that tells case apart (macOS can) would hide another checkout. Run here with the Mac's flag.
    if (NOT CMAKE_HOST_WIN32 AND NOT CMAKE_HOST_APPLE)
        make_tree(OtherCase)
        blob_digest_of("${OtherCase_ROOT}" _caseBefore)
        run_tool(SC2f "${FK}" scratch "${PINNED}" "-DCMAKE_HOST_APPLE=1" "-DSHADER_OUT=${OtherCase_ROOT}")
        eq("scratch --out another checkout with capitals in its path, names compared as on a Mac, is refused (exit)" "${SC2f_EXIT}" 3)
        run_tool(SC2g "${FK}" verify "${PINNED}" "-DCMAKE_HOST_APPLE=1" "-DSHADER_ANY_COMPILER=ON"
                 "-DSHADER_WORK=${OtherCase_ROOT}/assets/shaders")
        eq("... and so is SHADER_WORK there" "${SC2g_EXIT}" 3)
        blob_digest_of("${OtherCase_ROOT}" _caseAfter)
        eq("... and no blob of it changed" "${_caseAfter}" "${_caseBefore}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy "${WORK}/vert.spv.saved" "${FK}/assets/shaders/vert.spv")
    # One job only: the other blobs are the tree's committed ones, copied.
    file(REMOVE_RECURSE "${SCR}")
    run_tool(SC3 "${FK}" scratch "${PINNED}" "-DSHADER_OUT=${SCR}" "-DSHADER_ONLY=frag.spv")
    eq("scratch for one job (exit)" "${SC3_EXIT}" 0)
    file(GLOB _scratchBlobs "${SCR}/assets/shaders/*.spv")
    list(LENGTH _scratchBlobs _nScratch)
    eq("... still gives a complete run folder: ${SHADER_JOB_COUNT} blobs" "${_nScratch}" ${SHADER_JOB_COUNT})
    run_tool(SC4 "${FK}" scratch "${PINNED}")
    eq("scratch without an output folder is a usage error" "${SC4_EXIT}" 3)
    unset(ENV{FAKE_GLSLC_VERSION})

    # plan, against git.
    find_program(GIT_EXE git)
    if (NOT GIT_EXE)
        not_run("plan against a git repository: no git on this machine")
    else()
        make_tree(gp)
        set(GP "${gp_ROOT}")
        set(ENV{GIT_AUTHOR_NAME} "test")
        set(ENV{GIT_AUTHOR_EMAIL} "test@example.com")
        set(ENV{GIT_COMMITTER_NAME} "test")
        set(ENV{GIT_COMMITTER_EMAIL} "test@example.com")
        execute_process(COMMAND "${GIT_EXE}" init -q "${GP}" RESULT_VARIABLE _rc)
        execute_process(COMMAND "${GIT_EXE}" -C "${GP}" add -A RESULT_VARIABLE _rc2 OUTPUT_QUIET ERROR_QUIET)
        execute_process(COMMAND "${GIT_EXE}" -C "${GP}" commit -q -m base RESULT_VARIABLE _rc3 OUTPUT_QUIET ERROR_QUIET)
        eq("the plan test's repository was made (git commit exit)" "${_rc3}" 0)
        append_text("${GP}/assets/shaders/scene_ubo.glsl" "// planned change\n")
        run_tool(P1 "${GP}" plan "-DSHADER_BASE=HEAD")
        eq("plan against the base (exit)" "${P1_EXIT}" 0)
        string(REGEX MATCH "(^|\n)May-change:([^\n]*)" _m "${P1_OUT}")
        set(_may "${CMAKE_MATCH_2}")
        string(REGEX MATCHALL "[A-Za-z0-9_.]+\\.spv" _mayList "${_may}")
        list(SORT _mayList)
        eq("May-change is the ${SCENE_UBO_COUNT} jobs whose closure contains scene_ubo.glsl" "${_mayList}" "${SCENE_UBO_JOBS}")
        string(REGEX MATCH "(^|\n)Must-not-change:([^\n]*)" _m "${P1_OUT}")
        string(REGEX MATCHALL "[A-Za-z0-9_.]+\\.spv" _mustList "${CMAKE_MATCH_2}")
        list(LENGTH _mustList _nMust)
        eq("Must-not-change is the other ${OTHER_JOB_COUNT}" "${_nMust}" ${OTHER_JOB_COUNT})
        string(REPLACE ";" " " _mustText "${_mustList}")
        has("with no lock yet it says Stale-jobs cannot be told apart from May-change" "${P1_OUT}" "no lock yet")
        # The handoff it wrote is the handoff it accepts, and a handoff with another list is not.
        string(REPLACE ";" " " _uboText "${SCENE_UBO_JOBS}")
        write_handoff("${GP}" "2026-11-28-wave-test.md" pending "${_uboText}" "${_mustText}")
        run_tool(P2 "${GP}" plan "-DSHADER_BASE=HEAD" "-DSHADER_HANDOFF=${GP}/docs/handoffs/shaders/2026-11-28-wave-test.md")
        eq("plan --handoff against a handoff with the same May-change list agrees" "${P2_EXIT}" 0)
        write_handoff("${GP}" "2026-11-28-wave-test.md" pending "vert.spv" "")
        run_tool(P3 "${GP}" plan "-DSHADER_BASE=HEAD" "-DSHADER_HANDOFF=${GP}/docs/handoffs/shaders/2026-11-28-wave-test.md")
        eq("plan --handoff against a handoff with a shorter list says the handoff is stale (exit 1)" "${P3_EXIT}" 1)
        run_tool(P4 "${GP}" plan "-DSHADER_BASE=no-such-ref")
        eq("plan against a ref that does not exist is a usage error" "${P4_EXIT}" 3)
        run_tool(P5 "${GP}" plan)
        eq("plan with no base is a usage error" "${P5_EXIT}" 3)
        # Line endings in the BASE commit: a repository that kept CRLF there reads as the LF working tree it is checked
        # out as. (git hands the bytes over as they are; the tool normalises them as it does a file.)
        make_tree(gq)
        set(GQ "${gq_ROOT}")
        file(GLOB _gqText "${GQ}/assets/shaders/*.vert" "${GQ}/assets/shaders/*.frag" "${GQ}/assets/shaders/*.glsl")
        foreach (_f IN LISTS _gqText)
            to_crlf("${_f}")
        endforeach()
        execute_process(COMMAND "${GIT_EXE}" init -q "${GQ}" RESULT_VARIABLE _rc)
        execute_process(COMMAND "${GIT_EXE}" -C "${GQ}" -c core.autocrlf=false add -A OUTPUT_QUIET ERROR_QUIET)
        execute_process(COMMAND "${GIT_EXE}" -C "${GQ}" -c core.autocrlf=false commit -q -m crlf-base
            RESULT_VARIABLE _rc4 OUTPUT_QUIET ERROR_QUIET)
        eq("the CRLF repository was made" "${_rc4}" 0)
        foreach (_f IN LISTS _gqText)
            read_text("${_f}" _lf)
            file(WRITE "${_f}" "${_lf}")
        endforeach()
        run_tool(P7 "${GQ}" plan "-DSHADER_BASE=HEAD")
        eq("plan: a base with CRLF line endings against an LF tree (exit)" "${P7_EXIT}" 0)
        string(REGEX MATCH "(^|\n)May-change:([^\n]*)" _m "${P7_OUT}")
        string(REGEX MATCHALL "[A-Za-z0-9_.]+\\.spv" _mayList "${CMAKE_MATCH_2}")
        eq("... nothing may change: line endings are not a change" "${_mayList}" "")
        string(REGEX MATCH "(^|\n)Must-not-change:([^\n]*)" _m "${P7_OUT}")
        string(REGEX MATCHALL "[A-Za-z0-9_.]+\\.spv" _mustList "${CMAKE_MATCH_2}")
        list(LENGTH _mustList _nMust)
        eq("... and all ${SHADER_JOB_COUNT} jobs must not" "${_nMust}" ${SHADER_JOB_COUNT})

        # A new job has no base to compare with: it may change.
        string(REPLACE "\n)" "\n    \"grid.frag|grid_new.spv|-DNEW\"\n)" _planJobs "${_jobsOriginal}")
        file(WRITE "${GP}/cmake/ShaderJobs.cmake" "${_planJobs}")
        file(WRITE "${GP}/assets/shaders/grid_new.spv" "x")
        run_tool(P6 "${GP}" plan "-DSHADER_BASE=HEAD")
        string(REGEX MATCH "(^|\n)May-change:([^\n]*)" _m "${P6_OUT}")
        has("a job the base does not have is in May-change" "${CMAKE_MATCH_2}" "grid_new.spv")
    endif()
    unset(ENV{FAKE_GLSLC_LOG})
endif()

# ---------------------------------------------------------------------------------------------------------------------

get_property(_checks GLOBAL PROPERTY ST_CHECKS)
get_property(_fails GLOBAL PROPERTY ST_FAILS)
get_property(_notrun GLOBAL PROPERTY ST_NOTRUN)
if (_notrun AND NOT _fails)
    # ctest lists the test as Skipped for this line (tests/CMakeLists.txt): a run that left groups out is a smaller test, and
    # must not read as a pass. A run that FAILED never prints it, because a skip would hide the failure behind it.
    message("SKIPPED: test_shaderlock: ${_checks} checks, 0 failures, ${_notrun} group(s) NOT RUN (see above)")
elseif (_notrun)
    message("test_shaderlock: ${_checks} checks, ${_fails} failures, ${_notrun} group(s) not run (see above)")
else()
    message("test_shaderlock: ${_checks} checks, ${_fails} failures")
endif()
if (_fails)
    message(FATAL_ERROR "test_shaderlock: ${_fails} of ${_checks} checks failed")
endif()
