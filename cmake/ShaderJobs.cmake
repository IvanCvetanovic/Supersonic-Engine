# The shader jobs: one table, read by every tool that needs the list.
#
# CMakeLists.txt compiles from it (the Shaders target), and tools/ShaderTool.cmake, tools/check.sh, tools/git-hooks/pre-push
# and .github/workflows/ci.yml read it through `tools/shaders.sh jobs`. It used to be a list inside CMakeLists.txt that
# tools/check.sh and CI each read with a private regex of their own, and both regexes rejected a name with a digit in it
# and any .comp source: three copies of one fact, two of them guessing.
#
# A row is `source|output|arguments`, with the arguments separated by spaces and possibly none. The separator is `|` and
# not `=`, because an argument may carry an `=` of its own (-DNAME=1, --target-env=spirv1.4) and CMake's own split of a
# string at `=` would have dropped it. There is room in the format for what the next shader cards need: -I for an
# include folder, --target-env=spirv1.4 for ray queries, and a .comp source for a compute pass.
#
# Order matters: it is the order of the lock's rows (assets/shaders/shaders.lock) and of every report.
#
# This file is parsed by CMake itself (include) and must stay plain `set()` calls and the function below, because the
# tool also includes a copy of it from another commit (`tools/shaders.sh plan --base <ref>` reads the table the base
# commit had).

set(SUPERSONIC_SHADER_JOBS
    "shader.vert|vert.spv|"
    "shader.frag|frag.spv|"
    # The scene fragment shader without the lit surface, for the compact scene set (src/renderer/SceneLimits.hpp).
    "shader.frag|frag_compact.spv|-DSCENE_SPRITES_COMPACT"
    "world_shape.vert|world_shape_vert.spv|"
    "world_shape.frag|world_shape_frag.spv|"
    "grid.vert|grid_vert.spv|"
    "grid.frag|grid_frag.spv|"
    "sky.vert|sky_vert.spv|"
    "sky.frag|sky_frag.spv|"
    "shadow.vert|shadow_vert.spv|"
    "shadow.frag|shadow_frag.spv|"
    "shadow_cutout.frag|shadow_cutout_frag.spv|"
    "fullscreen.vert|fullscreen_vert.spv|"
    "bloom_bright.frag|bloom_bright.spv|"
    "bloom_blur.frag|bloom_blur.spv|"
    "bloom_composite.frag|bloom_composite.spv|"
    # The composite with the finishing a scene may ask for (card S21 B1); the plain one above is not edited.
    "bloom_composite_fx.frag|bloom_composite_fx.spv|"
    # Anti-aliasing of the composite's picture on a single-sampled target (card S21 B2).
    "fxaa.frag|fxaa.spv|"
    "screen_overlay.vert|screen_overlay_vert.spv|"
    "screen_overlay.frag|screen_overlay_frag.spv|"
    # The sample surface shaders (HK9), which a material names by their .spv path. Their CPU twins are src/renderer/SurfaceSamples.hpp.
    "surface_lava.frag|surface_lava.spv|"
    "surface_hologram.frag|surface_hologram.spv|"
    "surface_shield.frag|surface_shield.spv|"
)

# supersonic_shader_job_split(<row> <source var> <output var> <arguments var>)
function(supersonic_shader_job_split row srcVar outVar argsVar)
    if (NOT "${row}" MATCHES "^([^|]+)\\|([^|]+)\\|([^|]*)$")
        message(FATAL_ERROR "A shader job is 'source|output|arguments' (cmake/ShaderJobs.cmake); this one is '${row}'")
    endif()
    set(${srcVar} "${CMAKE_MATCH_1}" PARENT_SCOPE)
    set(${outVar} "${CMAKE_MATCH_2}" PARENT_SCOPE)
    set(${argsVar} "${CMAKE_MATCH_3}" PARENT_SCOPE)
endfunction()
