add_library(Assisi-Render)
Assisi_apply_defaults(Assisi-Render)

target_sources(Assisi-Render
  PUBLIC
    "include/Assisi/Render/AssetCache.hpp"
    "include/Assisi/Render/AssetSource.hpp"
    "include/Assisi/Render/Bloom.hpp"
    "include/Assisi/Render/BloomPass.hpp"
    "include/Assisi/Render/Buffer.hpp"
    "include/Assisi/Render/Celestial.hpp"
    "include/Assisi/Render/DrawItem.hpp"
    "include/Assisi/Render/CloudPass.hpp"
    "include/Assisi/Render/CloudQuality.hpp"
    "include/Assisi/Render/Clouds.hpp"
    "include/Assisi/Render/EnvironmentSettings.hpp"
    "include/Assisi/Render/Exposure.hpp"
    "include/Assisi/Render/ExposurePass.hpp"
    "include/Assisi/Render/Fog.hpp"
    "include/Assisi/Render/FogVolume.hpp"
    "include/Assisi/Render/FogVolumeBuffers.hpp"
    "include/Assisi/Render/FrameCapture.hpp"
    "include/Assisi/Render/Frustum.hpp"
    "include/Assisi/Render/GpuLayout.hpp"
    "include/Assisi/Render/GroundCache.hpp"
    "include/Assisi/Render/GroundCacheGrid.hpp"
    "include/Assisi/Render/GroundNoise.hpp"
    "include/Assisi/Render/Gusts.hpp"
    "include/Assisi/Render/Sway.hpp"
    "include/Assisi/Render/GpuTelemetry.hpp"
    "include/Assisi/Render/Impostor.hpp"
    "include/Assisi/Render/ImpostorMaker.hpp"
    "include/Assisi/Render/ImpostorSettings.hpp"
    "include/Assisi/Render/IndirectDrawInputs.hpp"
    "include/Assisi/Render/IndirectLighting.hpp"
    "include/Assisi/Render/LocalShadowCache.hpp"
    "include/Assisi/Render/LocalShadowPass.hpp"
    "include/Assisi/Render/Material.hpp"
    "include/Assisi/Render/MeshBuffer.hpp"
    "include/Assisi/Render/MeshCuller.hpp"
    "include/Assisi/Render/MeshPass.hpp"
    "include/Assisi/Render/PatchGrid.hpp"
    "include/Assisi/Render/PlacedMeshes.hpp"
    "include/Assisi/Render/PlacedMeshRenderer.hpp"
    "include/Assisi/Render/PostProcess.hpp"
    "include/Assisi/Render/PostProcessSettings.hpp"
    "include/Assisi/Render/RenderFrame.hpp"
    "include/Assisi/Render/RenderSystem.hpp"
    "include/Assisi/Render/SceneDistancePass.hpp"
    "include/Assisi/Render/ShaderModule.hpp"
    "include/Assisi/Render/ShadowAtlas.hpp"
    "include/Assisi/Render/ShadowCadence.hpp"
    "include/Assisi/Render/ShadowCascades.hpp"
    "include/Assisi/Render/ShadowScroll.hpp"
    "include/Assisi/Render/ShadowDepthRenderer.hpp"
    "include/Assisi/Render/ShadowDiagnostics.hpp"
    "include/Assisi/Render/ShadowImportance.hpp"
    "include/Assisi/Render/ShadowPass.hpp"
    "include/Assisi/Render/ShadowSettings.hpp"
    "include/Assisi/Render/ShadowView.hpp"
    "include/Assisi/Render/Sky.hpp"
    "include/Assisi/Render/SkyPass.hpp"
    "include/Assisi/Render/SkyProbe.hpp"
    "include/Assisi/Render/SkyProbeInputs.hpp"
    "include/Assisi/Render/SpecularIbl.hpp"
    "include/Assisi/Render/Ssao.hpp"
    "include/Assisi/Render/SsaoPass.hpp"
    "include/Assisi/Render/SsaoSettings.hpp"
    "include/Assisi/Render/TerrainGrid.hpp"
    "include/Assisi/Render/TerrainPainter.hpp"
    "include/Assisi/Render/TerrainRenderer.hpp"
    "include/Assisi/Render/Texture.hpp"
    "include/Assisi/Render/Tonemap.hpp"
    "include/Assisi/Render/Water.hpp"
    "include/Assisi/Render/WaterFrame.hpp"
    "include/Assisi/Render/WaterGrid.hpp"
    "include/Assisi/Render/WaterRenderer.hpp"
    "include/Assisi/Render/WhiteBalance.hpp"
    "include/Assisi/Render/ComputeShader.hpp"
    "include/Assisi/Render/ClusterGrid.hpp"
    "include/Assisi/Render/Vulkan/VulkanContext.hpp"
  PRIVATE
    "src/AssetCache.cpp"
    "src/AssetSource.cpp"
    "src/Bloom.cpp"
    "src/BloomPass.cpp"
    "src/Exposure.cpp"
    "src/CloudPass.cpp"
    "src/ExposurePass.cpp"
    "src/Water.cpp"
    "src/WaterGrid.cpp"
    "src/WaterRenderer.cpp"
    "src/WhiteBalance.cpp"
    "src/ShaderModule.cpp"
    "src/ClusterGrid.cpp"
    "src/ComputeShader.cpp"
    "src/Buffer.cpp"
    "src/LocalShadowCache.cpp"
    "src/LocalShadowPass.cpp"
    "src/Material.cpp"
    "src/MeshCuller.cpp"
    "src/MeshSkinner.cpp"
    "src/SkinScratch.cpp"
    "src/FogVolume.cpp"
    "src/FogVolumeBuffers.cpp"
    "src/FrameCapture.cpp"
    "src/FramePass.cpp"
    "src/Frustum.cpp"
    "src/GpuMarker.cpp"
    "src/GpuTelemetry.cpp"
    "src/GroundCache.cpp"
    "src/GroundCacheGrid.cpp"
    "src/GroundNoise.cpp"
    "src/Gusts.cpp"
    "src/Sway.cpp"
    "src/MeshPass.cpp"
    "src/MeshPassFrameConstants.cpp"
    "src/MeshPassFrameConstants.hpp"
    "src/PatchGrid.cpp"
    "src/Impostor.cpp"
    "src/ImpostorMaker.cpp"
    "src/PlacedMeshes.cpp"
    "src/PlacedMeshRenderer.cpp"
    "src/PostProcess.cpp"
    "src/SceneDistancePass.cpp"
    "src/ShadowAtlas.cpp"
    "src/ShadowCadence.cpp"
    "src/ShadowCascades.cpp"
    "src/ShadowScroll.cpp"
    "src/ShadowDepthRenderer.cpp"
    "src/ShadowDiagnostics.cpp"
    "src/ShadowImportance.cpp"
    "src/ShadowPass.cpp"
    "src/ShadowView.cpp"
    "src/SkyPass.cpp"
    "src/SkyProbe.cpp"
    "src/SsaoPass.cpp"
    "src/TerrainGrid.cpp"
    "src/TerrainPainter.cpp"
    "src/TerrainRenderer.cpp"
    "src/Texture.cpp"
    "src/VulkanContext.cpp"
)

target_include_directories(Assisi-Render
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(Assisi-Render
  PUBLIC
    Assisi::Core
    Assisi::Math
    # Geometry owns MeshData (exposed in MeshBuffer's API) and the mesh importer.
    Assisi::Geometry
    # Image owns DecodedImage and the layout arithmetic, both of which Texture's
    # API exposes; the codecs behind them stay private to that module.
    Assisi::Image
    Assisi::Window
    Assisi::Deps
    # nvrhi_vk (Vulkan backend) references symbols defined in nvrhi (common),
    # so it must precede nvrhi on the link line for single-pass static linkers (ld).
    nvrhi_vk
    nvrhi
    Vulkan::Headers
  PRIVATE
    # ImageProcess: an impostor's photos get their smaller copies and are
    # compressed as the game runs.
    Assisi::ImageProcess
    # GpuTelemetry dlopen()s NVML at runtime; dl is needed on Linux (no-op alias
    # on platforms that fold it into libc).
    ${CMAKE_DL_LIBS}
)

# PUBLIC for the same reason Chiara's gate is: GpuMarker.hpp is header-only, so
# every translation unit that includes it must agree with this library about
# whether the marker type exists.
if (ASSISI_ENABLE_GPU_MARKERS)
  target_compile_definitions(Assisi-Render PUBLIC ASSISI_ENABLE_GPU_MARKERS=1)
endif()

add_library(Assisi::Render ALIAS Assisi-Render)

if (ASSISI_BUILD_TESTS)
  add_subdirectory(tests)
endif()
