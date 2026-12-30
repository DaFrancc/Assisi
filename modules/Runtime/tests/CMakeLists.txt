# Components with requires/excludes rules, for the loaders' handling of them,
# and one with a norep field, for the cook's.
# Reflected through an INTERFACE library so the generated OBJECT library
# inherits the include dir and Runtime deps, as the ECS test components are.
add_library(Assisi-Runtime-TestComponents INTERFACE)
target_include_directories(Assisi-Runtime-TestComponents INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/support/include"
)
target_link_libraries(Assisi-Runtime-TestComponents INTERFACE Assisi::Runtime)
assisi_reflect(
  TARGET Assisi-Runtime-TestComponents
  HEADERS
    support/include/Assisi/Runtime/Tests/CookComponents.hpp
    support/include/Assisi/Runtime/Tests/RuleComponents.hpp
    support/include/Assisi/Runtime/Tests/SplineComponents.hpp
)

add_executable(Assisi-Runtime-Tests
  main.cpp
  TestBlueprintAuthoring.cpp
  TestBlueprintCacheThreading.cpp
  TestBlueprintExpansion.cpp
  TestBlueprintOverrides.cpp
  TestBlueprintPreparedForm.cpp
  TestBlueprintReexpand.cpp
  TestBlendedDraws.cpp
  TestCameraPath.cpp
  TestCameraProjection.cpp
  TestComponentRules.cpp
  TestCookedScene.cpp
  TestDrawItem.cpp
  TestGroundMaps.cpp
  TestIndirectResolve.cpp
  TestMaterialConstants.cpp
  TestMeshCuller.cpp
  TestPerfScenes.cpp
  TestPostProcessResolve.cpp
  TestFogVolumeGather.cpp
  TestFrustum.cpp
  TestSceneSerializer.cpp
  TestAnimationLayers.cpp
  TestAnimator.cpp
  TestAnimatorCompile.cpp
  TestAnimatorParams.cpp
  TestAnimationPlayback.cpp
  TestSkinnedMesh.cpp
  TestRig.cpp
  TestLifecycle.cpp
  TestLightingSystem.cpp
  TestLodSelection.cpp
  TestSkyResolve.cpp
  TestPlacedMeshesGather.cpp
  TestTerrainGather.cpp
  TestTerrainRules.cpp
  TestTimeOfDay.cpp
  TestWaterGather.cpp
  TestWindResolve.cpp
  TestWireGating.cpp
)

Assisi_apply_test_defaults(Assisi-Runtime-Tests)

# doctest is header-only (DOWNLOAD_ONLY); pull it in as SYSTEM headers so its
# macros don't trip our strict warning set.
target_include_directories(Assisi-Runtime-Tests SYSTEM PRIVATE
  "${doctest_SOURCE_DIR}"
)

target_link_libraries(Assisi-Runtime-Tests
  PRIVATE
    Assisi::Runtime
    Assisi::RuntimeImport
    Assisi-Runtime-TestComponents
)

# The serializer walks ComponentRegistry, which is populated by the static
# initializers reflectgen emits into the *-Generated OBJECT libraries, so pull
# their objects directly into the test link — otherwise no components are
# registered and Save/Load see an empty scene. Transform lives in the ECS layer
# (Assisi-ECS-Generated); the render-facing components in Assisi-Runtime-Generated.
# Listed explicitly rather than via assisi_link_reflections() so we don't drag in
# Physics-Generated (and thus Jolt) that this test doesn't otherwise link.
target_sources(Assisi-Runtime-Tests PRIVATE
  $<TARGET_OBJECTS:Assisi-ECS-Generated>
  $<TARGET_OBJECTS:Assisi-Runtime-Generated>
  $<TARGET_OBJECTS:Assisi-Runtime-TestComponents-Generated>
  # Path holds a Geometry::Spline, whose table Geometry's generated file defines.
  $<TARGET_OBJECTS:Assisi-Geometry-Generated>
  # A Terrain's heightmap loads through its asset kind.
  $<TARGET_OBJECTS:Assisi-Geometry-AssetKind>
)

Assisi_add_doctest_tests(Assisi-Runtime-Tests NAME Runtime)

set_target_properties(Assisi-Runtime-Tests PROPERTIES FOLDER "tests")
