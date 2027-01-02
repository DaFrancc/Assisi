add_executable(Assisi-Render-Tests
  main.cpp
  TestBloom.cpp
  TestCelestial.cpp
  TestClouds.cpp
  TestExposure.cpp
  TestFog.cpp
  TestFogVolume.cpp
  TestFrameCapture.cpp
  TestGroundCache.cpp
  TestGroundNoise.cpp
  TestGusts.cpp
  TestSway.cpp
  TestImpostor.cpp
  TestIndirectLighting.cpp
  TestLocalShadowCache.cpp
  TestLocalShadowViews.cpp
  TestMeshSkinner.cpp
  TestPlacedMeshes.cpp
  TestPostProcessChain.cpp
  TestPresentMode.cpp
  TestShadowAtlas.cpp
  TestShadowCadence.cpp
  TestShadowCascades.cpp
  TestShadowDiagnostics.cpp
  TestShadowImportance.cpp
  TestShadowReceiverPlane.cpp
  TestShadowScroll.cpp
  TestShadowSettings.cpp
  TestShadowTerminator.cpp
  TestShadowViews.cpp
  TestSkinScratch.cpp
  TestSky.cpp
  TestSpecularIbl.cpp
  TestSceneDepth.cpp
  TestSsao.cpp
  TestTonemap.cpp
  TestTerrainGrid.cpp
  TestWater.cpp
  TestWaterGrid.cpp
  TestWaterRenderer.cpp
  TestWhiteBalance.cpp
)

Assisi_apply_test_defaults(Assisi-Render-Tests)

# doctest is header-only (DOWNLOAD_ONLY); pull it in as SYSTEM headers so its
# macros don't trip our strict warning set.
target_include_directories(Assisi-Render-Tests SYSTEM PRIVATE
  "${doctest_SOURCE_DIR}"
)

target_link_libraries(Assisi-Render-Tests
  PRIVATE
    Assisi::Render
)

Assisi_add_doctest_tests(Assisi-Render-Tests NAME Render)

set_target_properties(Assisi-Render-Tests PROPERTIES FOLDER "tests")
