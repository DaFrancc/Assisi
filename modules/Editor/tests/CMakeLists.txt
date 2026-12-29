# Editor unit tests. EditHistory is deliberately light (Core/ECS/Runtime +
# nlohmann only), but the Editor *library* carries the whole App stack (ImGui,
# GLFW, Jolt via Assisi::App) — so the suite compiles the sources it tests
# directly rather than linking Assisi::Editor, keeping the test binary free of
# windowing/physics baggage.
add_executable(Assisi-Editor-Tests
  main.cpp
  TestColliderBlueprint.cpp
  TestColliderPose.cpp
  TestDoubleClick.cpp
  TestEditHistory.cpp
  TestEditorEvents.cpp
  TestGoldenImage.cpp
  TestEditorPreferences.cpp
  TestEntityPicking.cpp
  TestGizmoDrag.cpp
  TestInspectorFieldChrome.cpp
  TestInstanceGesture.cpp
  TestInstanceHistory.cpp
  TestListEdit.cpp
  TestOutlinePicking.cpp
  TestPrePlayState.cpp
  TestSkeletonOverlay.cpp
  TestSplineEdit.cpp
  TestSplineFields.cpp
  TestSystemSearch.cpp
  TestTerrainFields.cpp
  TestThickLines.cpp
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/ColliderBlueprint.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/ColliderPose.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/DoubleClick.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/EditHistory.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/EditorEvents.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/EditorPreferences.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/GizmoDrag.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/GoldenImage.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/InspectorFieldChrome.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/InstanceGesture.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/ListEdit.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/Overlay/LineVertices.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/PrePlayState.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/ScenePick.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/SkeletonOverlay.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/SplineEdit.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/SplineFields.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/SystemSearch.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/TerrainFields.cpp"
)

Assisi_apply_test_defaults(Assisi-Editor-Tests)

# GCC-only, optimized builds only: constructing a ComponentDelta (which holds two
# std::optional<nlohmann::json>) and moving it into the command variant makes GCC
# report a maybe-uninitialized read *inside nlohmann's move constructor*. Every
# member is explicitly initialized at the call site and restructuring the call
# does not shift it — it is a known false positive from inlining optional<json>
# through a variant. Scoped to this one file so the rest of the suite keeps the
# check.
if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  set_source_files_properties(TestEditHistory.cpp
    TARGET_DIRECTORY Assisi-Editor-Tests
    PROPERTIES COMPILE_OPTIONS -Wno-maybe-uninitialized)
endif()

# doctest is header-only; pull it in as SYSTEM headers so its macros don't trip
# our strict warning set.
target_include_directories(Assisi-Editor-Tests SYSTEM PRIVATE
  "${doctest_SOURCE_DIR}"
)

target_include_directories(Assisi-Editor-Tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../include"
  # Physics's headers alone, for the Collider a collider blueprint writes: the
  # struct needs no Jolt, and linking the module would bring it in.
  "${CMAKE_SOURCE_DIR}/modules/Physics/include"
)

target_link_libraries(Assisi-Editor-Tests
  PRIVATE
    Assisi::Runtime
    nlohmann_json::nlohmann_json
    # InspectorFieldChrome scopes an ImGui colour push, so the suite needs core
    # ImGui. It arrives through Assisi::Editor, which is the module that draws a
    # UI and therefore the one that links the toolkit.
    imgui::imgui
    # Components with requires/excludes rules, shared with the Runtime suite.
    Assisi-Runtime-TestComponents
    # Poem, a component holding lists of structs, for the list edits.
    Assisi-ECS-TestComponents
    # The PNG decoder the golden-picture check reads accepted pictures with.
    Assisi::ImageImport
)

# EditHistory walks ComponentRegistry, populated by the static initializers
# reflectgen emits into the *-Generated OBJECT libraries. Pull ECS + Runtime
# generated objects in so Transform / Parent / MeshRenderer / Camera register;
# listed explicitly (not via assisi_link_reflections) to avoid dragging in
# Physics-Generated + Jolt, which these tests don't exercise.
target_sources(Assisi-Editor-Tests PRIVATE
  $<TARGET_OBJECTS:Assisi-ECS-Generated>
  $<TARGET_OBJECTS:Assisi-Runtime-Generated>
  $<TARGET_OBJECTS:Assisi-Runtime-TestComponents-Generated>
  $<TARGET_OBJECTS:Assisi-ECS-TestComponents-Generated>
  # Path holds a Geometry::Spline, whose table Geometry's generated file defines.
  $<TARGET_OBJECTS:Assisi-Geometry-Generated>
)

Assisi_add_doctest_tests(Assisi-Editor-Tests NAME Editor)

set_target_properties(Assisi-Editor-Tests PROPERTIES FOLDER "tests")
