# Benchmarks. Off by default (SUPERSONIC_BUILD_BENCHMARKS): they are for measuring a
# change on a machine, not for CI, and a game building the engine as a subproject
# should not compile them.
#
# Each is one .cpp linked against SupersonicCore, like a suite, but not registered
# with ctest - a timing has no pass or fail, and a flaky threshold would be worse
# than none. They print numbers (and, for the physics step, a checksum) to compare
# before and after a change. Build in Release.

function(supersonic_add_benchmark name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE SupersonicCore)
    target_compile_features(${name} PRIVATE cxx_std_20)
    set_target_properties(${name} PROPERTIES FOLDER "benchmarks")
endfunction()

supersonic_add_benchmark(physics_bench)
supersonic_add_benchmark(dedupe_bench)

# The speed scenes, timed, and the .scene files tools/speed.py runs the engine against. It includes tests/SpeedScenes.hpp, which
# is the builders test_speed asserts exact counts on, so it takes the harness target for its include path (the tests directory):
# supersonic_add_benchmark links SupersonicCore only, and the harness is defined whether or not the engine's own suites are built.
supersonic_add_benchmark(speed_bench)
target_link_libraries(speed_bench PRIVATE Supersonic::TestHarness)

# Spawn and destroy of a four-entity prefab, with and without reuse, and fifty subtree destroys in a 5,000-entity world with and
# without a hierarchy (card S5, step 10): the measurement that decides whether a PrefabPool is built at all. Includes
# tests/AllocationCounter.hpp for the allocations, so it takes the harness target for the include path like speed_bench.
supersonic_add_benchmark(spawn_bench)
target_link_libraries(spawn_bench PRIVATE Supersonic::TestHarness)

# The transform pass at scale, shipped against a verbatim copy of the pass before its memo (card S17, steps 1 and 2): ms per pass over
# 2k, 10k and 50k entities, flat and in chains of four, with 0, 10 and 100 percent moved, and a bitwise checksum the two must agree on.
# Includes tests/LegacyTransform.hpp, so it takes the harness target for the include path like speed_bench.
supersonic_add_benchmark(transform_bench)
target_link_libraries(transform_bench PRIVATE Supersonic::TestHarness)

# Crowd-scale skinning (HK1, step 2): pose evaluation, the palette gather, the shadow seed and the eighteen pass signatures against the crowd
# size and the joints of a unit, with a bitwise checksum (tools/verify-skin-bench.sh).
supersonic_add_benchmark(skin_bench)

# The software mixer (card HK17): 64 looping voices for ten seconds, ms per second of audio and an FNV-1a checksum of the output;
# the default mix's checksum is held by tools/check.sh bench.
supersonic_add_benchmark(audio_bench)
# The `decode` rows (card HK19) read the fixtures of the audio suites, so it takes the harness target for the include path like speed_bench.
target_link_libraries(audio_bench PRIVATE Supersonic::TestHarness)

# The HUD's draw pass (card HK15): 2,000 elements on 1, 10 and 40 layers, element visits, ms and a checksum of the draw lists. No device: ImGui builds them.
supersonic_add_benchmark(ui_bench)

# The spatial grid (card HS1): the rebuild of 5,000 and 20,000 entries, radius, box, nearest and ray queries against walking them all, and a
# checksum of the answers. No registry, no device.
supersonic_add_benchmark(spatial_bench)

# The flow-field service (card HS3): a whole field and a budgeted one at 256, 512 and 1,024 cells a side, the direction of every cell
# and sixteen orders through the cache, with a checksum. No registry, no device.
supersonic_add_benchmark(flowfield_bench)

# The crowd (card HS6): a tick of local avoidance for 2,000 and 5,000 units, microseconds a unit alone and on the job system, and a checksum of
# where they ended up, which must be the same both ways. No device.
supersonic_add_benchmark(crowd_bench)

# The broadphase and the queries in a world of many colliders (card HS2): 2,000 static and 300 dynamic (most asleep), the sweep's share of a step
# and the cost of 200 raycasts and 50 overlaps over them.
supersonic_add_benchmark(broadphase_bench)
