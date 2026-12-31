# The engine side of Mondrian: what puts the core's draw list on screen. It is
# the only part that may name the renderer.
add_library(Assisi-MondrianEngine)
Assisi_apply_defaults(Assisi-MondrianEngine)

# The quad shaders as text, for the screens drawn through OpenGL before Vulkan is
# up. Made from the files the Vulkan ones are compiled from, so the two cannot
# draw differently.
set(_shader_dir "${CMAKE_SOURCE_DIR}/assets/shaders")
set(_embedder "${CMAKE_SOURCE_DIR}/tools/embedshader/embedshader.py")
set(_generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(_shader_header "${_generated_dir}/Assisi/Mondrian/Generated/OpenGlQuadShaders.hpp")
add_custom_command(
  OUTPUT  "${_shader_header}"
  COMMAND Python3::Interpreter "${_embedder}"
          --out "${_shader_header}" --depfile "${_shader_header}.d"
          --include-dir "${_shader_dir}"
          --namespace Assisi::Mondrian::Engine
          --version "430 core" --define MONDRIAN_OPENGL
          "kOpenGlQuadVertexShader=${_shader_dir}/mondrian_quad.vert"
          "kOpenGlQuadFragmentShader=${_shader_dir}/mondrian_quad.frag"
  DEPENDS "${_embedder}" "${_shader_dir}/mondrian_quad.vert" "${_shader_dir}/mondrian_quad.frag"
          "${_shader_dir}/mondrian/quad.glsl"
  DEPFILE "${_shader_header}.d"
  COMMENT "embedshader: Mondrian's quads for OpenGL"
  VERBATIM
)

target_sources(Assisi-MondrianEngine
  PUBLIC
    "include/Assisi/Mondrian/Engine/OpenGlQuads.hpp"
    "include/Assisi/Mondrian/Engine/QuadPass.hpp"
    "include/Assisi/Mondrian/Engine/UiImages.hpp"
  PRIVATE
    "${_shader_header}"
    "src/OpenGlQuads.cpp"
    "src/QuadPass.cpp"
    "src/UiImages.cpp"
)

target_include_directories(Assisi-MondrianEngine
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
  PRIVATE
    "${_generated_dir}"
)

target_link_libraries(Assisi-MondrianEngine
  PUBLIC
    Assisi::Mondrian
    Assisi::Render
)

add_library(Assisi::MondrianEngine ALIAS Assisi-MondrianEngine)
