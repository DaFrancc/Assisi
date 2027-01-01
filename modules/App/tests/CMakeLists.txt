# Systems the tests name from a level. Reflected on an INTERFACE lib rather than
# on the executable so the generated OBJECT library inherits the include dir and
# the App dependency the registration code needs — the same shape the NetSync
# tests use for their components.
add_library(Assisi-App-TestSystems INTERFACE)
target_include_directories(Assisi-App-TestSystems INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/support/include"
)
target_link_libraries(Assisi-App-TestSystems INTERFACE Assisi::App)
assisi_reflect(
  TARGET Assisi-App-TestSystems
  HEADERS
    support/include/Assisi/App/TestComponents.hpp
    support/include/Assisi/App/TestMessages.hpp
    support/include/Assisi/App/TestSystems.hpp
)

add_executable(Assisi-App-Tests
  main.cpp
  TestBlueprintLevel.cpp
  TestBlueprintVerbs.cpp
  TestJointBlueprint.cpp
  TestCameraBenchmark.cpp
  TestCharacterMove.cpp
  TestOscillate.cpp
  TestPerfCapture.cpp
  TestChildProcess.cpp
  TestConfigReader.cpp
  TestCookedAssets.cpp
  TestCursorSystems.cpp
  TestWorldWidgets.cpp
  TestScreenSurfaces.cpp
  TestCrashReport.cpp
  TestFixedStepClock.cpp
  TestFrameEvents.cpp
  TestInstanceViews.cpp
  TestAppConfig.cpp
  TestAudioEmitter.cpp
  TestLevelSystemsPrecheck.cpp
  TestNetwork.cpp
  TestOptionsConfig.cpp
  TestPlayerSettings.cpp
  TestPlayerSystems.cpp
  TestPoseStage.cpp
  TestJointAttachment.cpp
  TestSceneCamera.cpp
  TestSessionDriver.cpp
  TestShippedLevels.cpp
  TestSoundShadows.cpp
  TestLaunchBloom.cpp
  TestSplashConfig.cpp
  TestSplashTimeline.cpp
  TestStartupProgress.cpp
  TestStartupScene.cpp
  TestStepWorld.cpp
  TestSystemRegistry.cpp
  TestUiInputBridge.cpp
  TestUiMovies.cpp
  TestUndeclaredSystems.cpp
  TestWorld.cpp
  TestWorldContacts.cpp
  TestWorldEvents.cpp
  TestWorldStart.cpp
  # The session cases run in real time, a few seconds each, so they are spread
  # over files that ctest runs side by side.
  TestBlueprintReplication.cpp
  TestAnimationReplication.cpp
  PlayerSessionTesting.cpp
  TestPlayerSessionBodies.cpp
  TestPlayerSessionContact.cpp
  TestPlayerSessionGaps.cpp
  TestPlayerSessionGapWalks.cpp
  TestPlayerSessionMessages.cpp
  TestPlayerSessionOthers.cpp
  TestPlayerSessionOtherState.cpp
  TestPlayerSessionPlayerBodies.cpp
  TestPlayerSessionOwnCharacter.cpp
  TestPlayerSessionPlayers.cpp
  TestPlayerSessionReach.cpp
  TestPlayerSessionTicks.cpp
  TestPlayerSessionWalls.cpp
  TestPlayerSessionAnimation.cpp
)

Assisi_apply_test_defaults(Assisi-App-Tests)

# The typed-view test spawns the *same* blueprints the build generated views
# from, so it has to reach the directory the generator read. Handed in rather
# than copied into the test: a second copy of the fixtures would drift, and the
# whole point of the test is that the generated names and the runtime names
# cannot drift.
target_compile_definitions(Assisi-App-Tests PRIVATE
  ASSISI_INSTANCE_VIEW_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/blueprints"
  # A real sound for the emitter tests, read from the Audio tests' fixtures
  # rather than kept as a second copy.
  ASSISI_AUDIO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../Audio/tests/fixtures"
  # The same for a movie with sound and one without.
  ASSISI_MOVIE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../Movie/tests/fixtures"
)
# The generated header this includes is ordered by Assisi::App, which the
# generator target is attached to — stating it again here would be a forward
# reference, because this file is configured before the top-level call runs.

target_include_directories(Assisi-App-Tests SYSTEM PRIVATE
  "${doctest_SOURCE_DIR}"
)

# LogCapture.hpp, for the tests here whose subject is a log line. Reached in the
# Runtime tests rather than copied for the reason stated above about fixtures: a
# second copy drifts, and both copies claim to be the one the logger installs.
target_include_directories(Assisi-App-Tests PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../../Runtime/tests"
)

target_link_libraries(Assisi-App-Tests
  PRIVATE
    Assisi::App
    Assisi-App-TestSystems
    Assisi::TestSupport
    # The animator compiler, for the session tests that give characters built in
    # code an animator written in the test.
    Assisi::RuntimeImport
)

# Scene indexes pools by ComponentId, which the static initializers reflectgen
# emits into the *-Generated OBJECT libraries populate. Without their objects in
# the link, Transform/Collider have no id and Scene::Add asserts. TestWorld
# steps real physics, so Physics-Generated is wanted here (unlike the Runtime
# tests, which deliberately avoid dragging in Jolt).
target_sources(Assisi-App-Tests PRIVATE
  $<TARGET_OBJECTS:Assisi-ECS-Generated>
  $<TARGET_OBJECTS:Assisi-Runtime-Generated>
  $<TARGET_OBJECTS:Assisi-Physics-Generated>
  $<TARGET_OBJECTS:Assisi-App-TestSystems-Generated>
  # AppConfig and InputBindings are AASSETs, and OptionsConfig reaches the
  # latter through the registry. Without these objects every config reads as an
  # unregistered type and the tests would assert against a loader that cannot
  # see what it loads.
  $<TARGET_OBJECTS:Assisi-App-Generated>
  $<TARGET_OBJECTS:Assisi-Window-Generated>
  # MaterialData, which the cooked asset source reads back through the registry.
  $<TARGET_OBJECTS:Assisi-Geometry-Generated>
  # The screen document's field table, which reading a cooked screen walks.
  $<TARGET_OBJECTS:Assisi-Mondrian-Generated>
  # The sound kind, so the emitter tests load a real sound through the asset store.
  $<TARGET_OBJECTS:Assisi-Audio-AssetKind>
  # Replicated is an ACOMP in NetSync; without its registrations the loader has
  # no ComponentId for it and a blueprint declaring one silently gets an entity
  # that never replicates.
  $<TARGET_OBJECTS:Assisi-NetSync-Generated>
)

Assisi_add_doctest_tests(Assisi-App-Tests NAME App)

# A program that crashes on purpose under the engine's crash handlers, for
# TestCrashReport.cpp: a real crash, a real crashpad_handler and the real
# reporter it starts, without a game around them. The handler goes beside it, as
# it goes beside a game.
add_executable(Assisi-CrashHelper CrashHelper.cpp)
Assisi_apply_defaults(Assisi-CrashHelper)
target_link_libraries(Assisi-CrashHelper PRIVATE Assisi::App)
assisi_link_reflections(Assisi-CrashHelper)
add_dependencies(Assisi-App-Tests Assisi-CrashHelper)
if (TARGET crashpad_handler)
  add_custom_command(TARGET Assisi-CrashHelper POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:crashpad_handler>"
            "$<TARGET_FILE_DIR:Assisi-CrashHelper>"
    VERBATIM)
  add_dependencies(Assisi-CrashHelper crashpad_handler)
  target_compile_definitions(Assisi-App-Tests PRIVATE ASSISI_CRASHPAD)
endif()
target_compile_definitions(Assisi-App-Tests PRIVATE ASSISI_CRASH_HELPER="$<TARGET_FILE:Assisi-CrashHelper>")

# The session cases run real sockets in real time. Packed in with a test on
# every other CPU, a client's clock reads the time it waited for one as a slow
# link and corrects itself, which a case that checks it settled fails on. A
# second CPU held for each keeps ctest from running them on a full machine.
set_tests_properties(
  App.TestPlayerSessionContact
  App.TestPlayerSessionGaps
  App.TestPlayerSessionGapWalks
  App.TestPlayerSessionMessages
  App.TestPlayerSessionOthers
  App.TestPlayerSessionOwnCharacter
  App.TestPlayerSessionPlayers
  App.TestPlayerSessionTicks
  App.TestPlayerSessionWalls
  PROPERTIES PROCESSORS 2)

set_target_properties(Assisi-App-Tests PROPERTIES FOLDER "tests")
