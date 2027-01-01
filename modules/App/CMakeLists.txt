add_library(Assisi-App)
Assisi_apply_defaults(Assisi-App)

target_sources(Assisi-App
  PUBLIC
    "include/Assisi/App/AppConfig.hpp"
    "include/Assisi/App/AppPasses.hpp"
    "include/Assisi/App/Application.hpp"
    "include/Assisi/App/AnimationSystems.hpp"
    "include/Assisi/App/AudioSystems.hpp"
    "include/Assisi/App/BlueprintVerbs.hpp"
    "include/Assisi/App/CameraBenchmark.hpp"
    "include/Assisi/App/ChildProcess.hpp"
    "include/Assisi/App/ContentSet.hpp"
    "include/Assisi/App/CookedAssets.hpp"
    "include/Assisi/App/CrashReport.hpp"
    "include/Assisi/App/CrashReporter.hpp"
    "include/Assisi/App/FixedStepClock.hpp"
    "include/Assisi/App/GameApp.hpp"
    "include/Assisi/App/InputSetup.hpp"
    "include/Assisi/App/LevelRuntime.hpp"
    "include/Assisi/App/Network.hpp"
    "include/Assisi/App/OptionsConfig.hpp"
    "include/Assisi/App/PlayerComponents.hpp"
    "include/Assisi/App/PlayerSettings.hpp"
    "include/Assisi/App/PlayerSystems.hpp"
    "include/Assisi/App/ResourceStore.hpp"
    "include/Assisi/App/SceneCamera.hpp"
    "include/Assisi/App/ScreenSurfaces.hpp"
    "include/Assisi/App/SessionDriver.hpp"
    "include/Assisi/App/SessionTypes.hpp"
    "include/Assisi/App/SimulatedSounds.hpp"
    "include/Assisi/App/SoundShadows.hpp"
    "include/Assisi/App/LaunchBloom.hpp"
    "include/Assisi/App/SplashConfig.hpp"
    "include/Assisi/App/SplashTimeline.hpp"
    "include/Assisi/App/LevelLoadStatus.hpp"
    "include/Assisi/App/StartupProgress.hpp"
    "include/Assisi/App/StartupScreens.hpp"
    "include/Assisi/App/StepWorld.hpp"
    "include/Assisi/App/MotionSystems.hpp"
    "include/Assisi/App/SystemCatalog.hpp"
    "include/Assisi/App/SystemRegistry.hpp"
    "include/Assisi/App/UiInputBridge.hpp"
    "include/Assisi/App/UiMovies.hpp"
    "include/Assisi/App/World.hpp"
    "include/Assisi/App/WorldFrame.hpp"
    "include/Assisi/App/WorldWidgets.hpp"
  PRIVATE
    "src/AppConfig.cpp"
    "src/AppPasses.cpp"
    "src/Application.cpp"
    "src/AnimationSystems.cpp"
    "src/AudioSystems.cpp"
    "src/BlueprintVerbs.cpp"
    "src/BlueprintReplication.cpp"
    "src/PlayerSession.cpp"
    "src/NetworkedPlay.cpp"
    "src/CameraBenchmark.cpp"
    "src/ChildProcess.cpp"
    "src/ChiaraCapture.cpp"
    "src/ContentSet.cpp"
    "src/CookedAssets.cpp"
    "src/CrashReport.cpp"
    "src/CrashReporter.cpp"
    "src/FixedStepClock.cpp"
    "src/GameApp.cpp"
    "src/InputSetup.cpp"
    "src/LevelRuntime.cpp"
    "src/Network.cpp"
    "src/OptionsConfig.cpp"
    "src/PlayerSettings.cpp"
    "src/PlayerSystems.cpp"
    "src/SceneCamera.cpp"
    "src/ScreenSurfaces.cpp"
    "src/SessionDriver.cpp"
    "src/SessionTypes.cpp"
    "src/SimulatedSounds.cpp"
    "src/SoundShadows.cpp"
    "src/LaunchBloom.cpp"
    "src/SplashConfig.cpp"
    "src/SplashTimeline.cpp"
    "src/StartupProgress.cpp"
    "src/StartupScene.cpp"
    "src/StartupScreens.cpp"
    "src/StepWorld.cpp"
    "src/PerfCapture.cpp"
    "src/MotionSystems.cpp"
    "src/SystemCatalog.cpp"
    "src/SystemRegistry.cpp"
    "src/UiInputBridge.cpp"
    "src/UiMovies.cpp"
    "src/World.cpp"
    "src/WorldFrame.cpp"
    "src/WorldWidgets.cpp"
)

target_include_directories(Assisi-App
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

# Assisi::Debug is deliberately absent, and so is any debug UI toolkit.
# Application owns the game UI, Mondrian, and draws it before the capture point;
# OnRenderUi hands the last slot in the frame to whoever overrode it, and that
# subclass links what it draws with. That is what lets the Game executable ship
# without the editor's UI.
target_link_libraries(Assisi-App
  PUBLIC
    Assisi::Core
    # Every windowed game has a mixer: Application owns it.
    Assisi::Audio
    # Application plays the movies its UI shows.
    Assisi::Movie
    # Every app owns a Steam client, the stand-in when it does not use Steam.
    Assisi::Steam
    Assisi::Window
    Assisi::Render
    Assisi::ECS
    Assisi::Runtime
    Assisi::Physics
    Assisi::MondrianEngine
    Assisi::Deps
  PRIVATE
    nlohmann_json::nlohmann_json
)

# Only when networking is on, and only for BlueprintReplication.cpp — the
# adapters that let NetSync replicate blueprints without knowing what one is.
# Acyclic: NetSync links Core/ECS/Math/Net/Physics and neither App nor Runtime,
# which is exactly why the provider/expander seams exist.
target_link_libraries(Assisi-App PUBLIC Assisi::NetSync)

# Linux minidumps: CrashReport.cpp has a crash start crashpad_handler.
if (TARGET crashpad_client)
  target_link_libraries(Assisi-App PRIVATE crashpad_client)
  target_compile_definitions(Assisi-App PRIVATE ASSISI_CRASHPAD)
endif()

# The engine's own systems and events. A declaration in a scanned header *is* the
# registration — the generated OBJECT library is pulled fully into every final
# link, so a level naming "Oscillate" finds it without anyone calling a registrar.
#
# SystemRegistry.hpp is here for its AEVENT alone: QuitRequested is what a Quit
# button in a screen file names, and an event declared in a header nothing scans
# is an event no file can push.
assisi_reflect(
  TARGET Assisi-App
  HEADERS
    include/Assisi/App/AnimationSystems.hpp
    include/Assisi/App/AppConfig.hpp
    include/Assisi/App/AudioSystems.hpp
    include/Assisi/App/CrashReporter.hpp
    include/Assisi/App/PlayerComponents.hpp
    include/Assisi/App/PlayerSystems.hpp
    include/Assisi/App/MotionSystems.hpp
    include/Assisi/App/ScreenSurfaces.hpp
    include/Assisi/App/SessionTypes.hpp
    include/Assisi/App/SimulatedSounds.hpp
    include/Assisi/App/SoundShadows.hpp
    include/Assisi/App/SplashConfig.hpp
    include/Assisi/App/SystemRegistry.hpp
    include/Assisi/App/WorldWidgets.hpp
)

# The frame's passes around the scene: ordered from their declarations and
# recorded by the walk generated here.
assisi_generate_passes(
  TARGET       Assisi-App
  HEADER       include/Assisi/App/AppPasses.hpp
  INCLUDE_ROOT include
  GRAPH        App
  BASE_LIST    "${CMAKE_BINARY_DIR}/generated/passes/app-base-passes.txt"
)

add_library(Assisi::App ALIAS Assisi-App)

if (ASSISI_BUILD_TESTS)
  add_subdirectory(tests)
endif()