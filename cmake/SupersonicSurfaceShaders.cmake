# A game's own surface shaders (HK9): the fragment shader a material names (MaterialComponent::surfaceShaderPath).
#
#     supersonic_add_surface_shader(<target> <source.frag> <output dir>)
#
# compiles <source.frag> into <output dir>/<name>.spv, where <name> is the source's file name without its last extension, and
# makes <target> depend on it. The shader is written against surface_interface.glsl (src/renderer/surface/), which it
# includes by name; the compiler is given -I for that folder and for the engine's assets/shaders.
#
# The compiler is the one the engine's own Shaders target found (GLSL_COMPILER: glslc or glslang), and the same pin guard
# applies to it (cmake/ShaderPin.cmake): with a populated assets/shaders/shaders.lock, a compiler that is not the pin writes
# into <build>/shader-scratch/ and says so. With no compiler nothing is built and the configure warns: a game that ships the
# .spv then builds it on a machine that has one. A shader's own includes are not tracked; touch the source to rebuild.
#
# The engine does not validate the module: an invalid one is stopped by the engine's header and completeness check and
# otherwise by the driver, which is checked on lavapipe only (README.md, "A game's own surface shaders").

include("${CMAKE_CURRENT_LIST_DIR}/ShaderPin.cmake")
# Where the engine is, for a function called from a game's own directory.
set_property(GLOBAL PROPERTY SUPERSONIC_SURFACE_ENGINE_DIR "${CMAKE_CURRENT_LIST_DIR}/..")

function(supersonic_add_surface_shader target source outputDir)
    if (NOT TARGET ${target})
        message(FATAL_ERROR "supersonic_add_surface_shader: there is no target '${target}' to build the shader for")
    endif()
    get_filename_component(_source "${source}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if (NOT EXISTS "${_source}")
        message(FATAL_ERROR "supersonic_add_surface_shader: ${_source} does not exist")
    endif()
    get_filename_component(_name "${_source}" NAME_WLE)
    get_filename_component(_outDir "${outputDir}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_BINARY_DIR}")

    if (NOT GLSL_COMPILER)
        message(WARNING "supersonic_add_surface_shader: no GLSL compiler found, so ${_name}.spv is not built. "
                        "A material that names it draws with the stock shader until it is.")
        return()
    endif()

    get_property(_engine GLOBAL PROPERTY SUPERSONIC_SURFACE_ENGINE_DIR)
    supersonic_shader_guard("${GLSL_COMPILER}" "${_engine}/assets/shaders" "${CMAKE_BINARY_DIR}/shader-scratch/surface"
        "${SUPERSONIC_SHADERS_INTO_SOURCE}" _guardDir _guardNote)
    # The guard answers with the shader folder itself when the compiler may write where it was asked to.
    if (NOT "${_guardDir}" STREQUAL "${_engine}/assets/shaders")
        message(STATUS "${_guardNote}")
        set(_outDir "${_guardDir}")
    endif()
    file(MAKE_DIRECTORY "${_outDir}")
    set(_output "${_outDir}/${_name}.spv")

    get_filename_component(_compilerName "${GLSL_COMPILER}" NAME_WE)
    set(_flags -I "${_engine}/src/renderer/surface" -I "${_engine}/assets/shaders")
    if (_compilerName MATCHES "^glslang")
        set(_command "${GLSL_COMPILER}" -V "-I${_engine}/src/renderer/surface" "-I${_engine}/assets/shaders" "${_source}" -o "${_output}")
    else()
        set(_command "${GLSL_COMPILER}" ${_flags} "${_source}" -o "${_output}")
    endif()

    file(GLOB _includes CONFIGURE_DEPENDS "${_engine}/assets/shaders/*.glsl" "${_engine}/src/renderer/surface/*.glsl")
    add_custom_command(
        OUTPUT "${_output}"
        COMMAND ${_command}
        DEPENDS "${_source}" ${_includes}
        COMMENT "Compiling surface shader ${_name}.spv"
        VERBATIM)
    add_custom_target(${target}_surface_${_name} DEPENDS "${_output}")
    add_dependencies(${target} ${target}_surface_${_name})
endfunction()
