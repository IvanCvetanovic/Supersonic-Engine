# The control of the subproject leg's CACHE (HU17, C7 fix pass; tools/check.sh options).
#
# A CMake cache REMEMBERS an option's value from the first configure of a tree: `option(SUPERSONIC_BUILD_EDITOR "..." ${SUPERSONIC_IS_TOP_LEVEL})` that read OFF the first
# time is OFF in that tree for ever, and a default that later became ON changes nothing there. The subproject leg configures trees that persist between runs, so without
# clearing those entries it would pass on every machine that had run it once, whatever the engine's defaults had become (reviewers found it blind to the mutants S1 to S3).
# The leg clears them with `-USUPERSONIC_BUILD_*` before any `-D`; this folder shows, on a project too small to cost anything, that the hazard is real and that the leg's own
# arguments defeat it: the same four options as the engine declares, with a default the caller gives.
#
#   cmake -S tests/subproject/cache-control -B b -DCACHE_CONTROL_DEFAULT=OFF                  every option cached OFF
#   cmake -S tests/subproject/cache-control -B b -DCACHE_CONTROL_DEFAULT=ON                   a flipped default, nothing cleared: still OFF (the hazard)
#   cmake -S tests/subproject/cache-control -B b '-USUPERSONIC_BUILD_*' -DCACHE_CONTROL_DEFAULT=ON      the leg's arguments: ON
cmake_minimum_required(VERSION 3.20)
project(SupersonicSubprojectCacheControl LANGUAGES NONE)
set(CACHE_CONTROL_DEFAULT OFF CACHE STRING "The default the options below are declared with")
foreach (_option IN ITEMS SUPERSONIC_BUILD_EDITOR SUPERSONIC_BUILD_HEADLESS SUPERSONIC_BUILD_SCRIPT_PLUGIN SUPERSONIC_BUILD_TESTS)
    option(${_option} "cache control: declared with the default the caller gave" ${CACHE_CONTROL_DEFAULT})
endforeach()
