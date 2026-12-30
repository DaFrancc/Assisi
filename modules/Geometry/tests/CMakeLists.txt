add_executable(Assisi-Geometry-Tests
  main.cpp
  TestAnimationBlend.cpp
  TestAnimationExtract.cpp
  TestAnimationSampling.cpp
  TestBlendSpaceFile.cpp
  TestBounds.cpp
  TestCollisionImport.cpp
  TestCookedMesh.cpp
  TestMeshBounds.cpp
  TestDefaultMeshes.cpp
  TestGroundMask.cpp
  TestGroundRules.cpp
  TestHeightmap.cpp
  TestMeshImporter.cpp
  TestSkinImport.cpp
  TestPlacementList.cpp
  TestPose.cpp
  TestMeshValidate.cpp
  TestSmoothingCheck.cpp
  TestMaterialChannels.cpp
  TestMaterialFile.cpp
  TestMaterialAuthoring.cpp
  TestAssetImport.cpp
  TestSpline.cpp
)

Assisi_apply_test_defaults(Assisi-Geometry-Tests)

# doctest is header-only (DOWNLOAD_ONLY); pull it in as SYSTEM headers so its
# macros don't trip our strict warning set.
target_include_directories(Assisi-Geometry-Tests SYSTEM PRIVATE
  "${doctest_SOURCE_DIR}"
)

target_link_libraries(Assisi-Geometry-Tests
  PRIVATE
    Assisi::GeometryImport
)

# LogCapture.hpp, for the import tests whose subject is a warning. Reached in the
# Runtime tests rather than copied: a second copy drifts, and both copies would
# claim to be the one sink the logger installs.
target_include_directories(Assisi-Geometry-Tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../Runtime/tests"
)

# MaterialData's AssetTypeRegistry registration lives in the generated OBJECT
# library; force its TU into the test link (OBJECT libs are otherwise only
# pulled in on demand) so DeserializeMaterial/SerializeMaterial find the meta.
# The asset kinds and their cook steps likewise.
target_sources(Assisi-Geometry-Tests PRIVATE
  $<TARGET_OBJECTS:Assisi-Geometry-Generated>
  $<TARGET_OBJECTS:Assisi-Geometry-AssetKind>
  $<TARGET_OBJECTS:Assisi-Geometry-AssetCook>
)

Assisi_add_doctest_tests(Assisi-Geometry-Tests NAME Geometry)

set_target_properties(Assisi-Geometry-Tests PROPERTIES FOLDER "tests")
