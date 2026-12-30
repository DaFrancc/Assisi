# The project splits in two:
#
#   src/     the game itself — its systems and components. Everything here is
#            picked up by glob, so adding a file to the game is only ever
#            creating it. CONFIGURE_DEPENDS re-runs the glob on every build, so a
#            new file is seen without anyone re-running CMake by hand.
#   launch/  how the game starts: the two main()s, their argument parsing, and
#            the headless server. A game can change these but rarely needs to,
#            so they are listed by name and kept out of the way.
#
# Both are compiled into one static library that both executables link, so the
# two binaries cannot drift in what they contain. The reflection registrations
# deliberately do NOT live here — see the INTERFACE library below for why an
# archive is the wrong place for them.
add_library(Assisi-GameLib STATIC)
Assisi_apply_defaults(Assisi-GameLib)

file(GLOB_RECURSE _game_sources CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE _game_headers CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h")

# The sample game's player is the first-person template, built from where it
# lives so every engine build keeps the template compiling. A project made from
# the template copies templates/first-person/src/ into its own src/ instead,
# where the globs above pick it up, and drops everything below that names the
# template. Its includes are relative to its own src/, as a game's are.
set(_template_src "${CMAKE_SOURCE_DIR}/templates/first-person/src")
file(GLOB_RECURSE _template_sources CONFIGURE_DEPENDS "${_template_src}/*.cpp")
file(GLOB_RECURSE _template_headers CONFIGURE_DEPENDS "${_template_src}/*.hpp")

target_sources(Assisi-GameLib
  PRIVATE
    ${_game_sources}
    ${_game_headers}
    ${_template_sources}
    ${_template_headers}
    "launch/LaunchArgs.cpp"
    "launch/LaunchArgs.hpp"
    "launch/ServerApp.cpp"
    "launch/ServerApp.hpp"
)

target_include_directories(Assisi-GameLib
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/launch"
    "${_template_src}"
)

target_link_libraries(Assisi-GameLib
  PUBLIC
    # ServerApp derives from Application directly and never touches the editor.
    Assisi::App
    Assisi::Physics
)

target_link_libraries(Assisi-GameLib PUBLIC Assisi::NetSync)

# The game's own ASYSTEM and ACOMP declarations. Scanning them is what puts them
# in the catalog: a level names a system, and the declaration in a reflected
# header is the registration — there is no registerGameSystems to call.
#
# Every header under src/ is scanned, not a hand-kept list of the annotated
# ones. A header missing from such a list compiles and links fine and simply
# never registers, which is a failure nothing reports. A header with no
# annotations costs one empty generated file, and a src/ with no headers at all
# reflects nothing rather than failing to configure.
#
# Reflected on an INTERFACE lib rather than on Assisi-GameLib, and the generated
# objects are added to each executable rather than to the archive. Both halves
# matter: assisi_reflect links its generated OBJECT library into its target, and
# a static library would let the linker drop those objects as unreferenced —
# which silently discards every registration in them.
add_library(Assisi-Game-Systems INTERFACE)
target_include_directories(Assisi-Game-Systems INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(Assisi-Game-Systems INTERFACE Assisi::App)
if (_game_headers)
  assisi_reflect(
    TARGET       Assisi-Game-Systems
    INCLUDE_ROOT src
    HEADERS      ${_game_headers}
  )
endif()

# The template's declarations, the same way. A target of their own because a
# reflected target has one include root, and the template's is its own src/.
add_library(Assisi-FirstPerson-Systems INTERFACE)
target_include_directories(Assisi-FirstPerson-Systems INTERFACE "${_template_src}")
target_link_libraries(Assisi-FirstPerson-Systems INTERFACE Assisi::App)
assisi_reflect(
  TARGET       Assisi-FirstPerson-Systems
  INCLUDE_ROOT "${_template_src}"
  HEADERS      ${_template_headers}
)

# --- The two executables.
#
# Game links no editor and has no way to reach one; GameEditor is the same game
# with Assisi::Editor on top. The editor is a library rather than its own
# executable because reflection registers per final binary — a separate editor
# process could not inspect the components this project's code declares.
#
# Game is out of the default build: editor iteration is the common case, and a
# second full link of every reflected type is time spent on a binary nobody is
# running. Ask for it by name (`--target Assisi-Game`, or `./assisi build --game`).
#
# The targets are called Assisi-Game and Assisi-GameEditor in every project. The
# files they build are named by executable-name.txt, which `./assisi rename`
# writes and the build tool and scripts read, so a game's own name is in one
# place and never in a line an engine update also changes.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "executable-name.txt")
file(STRINGS "executable-name.txt" GAME_EXECUTABLE_NAME LIMIT_COUNT 1)
if (NOT GAME_EXECUTABLE_NAME MATCHES "^[A-Za-z0-9][A-Za-z0-9_-]*$")
  message(FATAL_ERROR "apps/game/executable-name.txt holds '${GAME_EXECUTABLE_NAME}', which is not an executable "
                      "name. Set it with ./assisi rename.")
endif()

add_executable(Assisi-Game EXCLUDE_FROM_ALL)
Assisi_apply_defaults(Assisi-Game)
set_target_properties(Assisi-Game PROPERTIES OUTPUT_NAME "${GAME_EXECUTABLE_NAME}")
target_compile_definitions(Assisi-Game PRIVATE EXECUTABLE_NAME="${GAME_EXECUTABLE_NAME}")
target_sources(Assisi-Game PRIVATE "launch/GameMain.cpp")
target_link_libraries(Assisi-Game PRIVATE Assisi-GameLib Assisi-Game-Systems Assisi-FirstPerson-Systems)
if (ASSISI_PAK_OVERRIDES)
  target_compile_definitions(Assisi-Game PRIVATE ASSISI_PAK_OVERRIDES)
endif()
# Windows opens a console window for every console-subsystem program it launches,
# so a player double-clicking the game would get one beside it. A GUI-subsystem
# program gets none; main() stays the entry point rather than WinMain, and
# GameMain borrows the terminal's console when there is one to borrow.
if (WIN32)
  set_target_properties(Assisi-Game PROPERTIES WIN32_EXECUTABLE ON)
  if (MSVC)
    target_link_options(Assisi-Game PRIVATE /ENTRY:mainCRTStartup)
  endif()
endif()
# The C++ runtime goes inside the game, so a player needs no libstdc++ or
# libgcc_s of their own — and none at least as new as the build machine's
# compiler. glibc stays shared: a static one cannot load the Vulkan driver or the
# windowing libraries.
#
# The static runtime is a separate distro package (libstdc++-static on Fedora,
# included with the compiler on Debian and Arch). Without it a Release
# configure stops and names it, since that build is the one players receive; any
# other build links the runtime shared and says so, and GameNeedsOnlySystemLibraries
# fails until it is installed.
if (CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT WIN32 AND NOT APPLE)
  include(CheckCXXSourceCompiles)
  set(CMAKE_REQUIRED_LINK_OPTIONS -static-libstdc++ -static-libgcc)
  check_cxx_source_compiles("#include <string>\nint main() { return static_cast<int>(std::string(\"x\").size()) - 1; }"
                            ASSISI_HAVE_STATIC_LIBSTDCXX)
  unset(CMAKE_REQUIRED_LINK_OPTIONS)
  if (ASSISI_HAVE_STATIC_LIBSTDCXX)
    target_link_options(Assisi-Game PRIVATE -static-libstdc++ -static-libgcc)
    # The game links C code (GLFW, libsodium), so CMake adds the C compiler's
    # implicit libraries to a link the C++ driver already completes, and on some
    # toolchains (Fedora's GCC) that list names libgcc_s. Placed ahead of the
    # driver's own static libgcc_eh, it resolves the unwinder and puts libgcc_s
    # back in the dynamic section that -static-libgcc took it out of.
    foreach(_language C ASM)
      list(REMOVE_ITEM CMAKE_${_language}_IMPLICIT_LINK_LIBRARIES gcc_s gcc_s_asneeded)
    endforeach()
  elseif (CMAKE_BUILD_TYPE STREQUAL "Release")
    message(FATAL_ERROR "The game links the C++ runtime statically, and this toolchain has no static "
                        "libstdc++. Install it (on Fedora: libstdc++-static) and configure again.")
  else()
    message(WARNING "No static libstdc++: the game links the C++ runtime shared in this build. "
                    "Install it (on Fedora: libstdc++-static) for a game that runs without one.")
  endif()
endif()

add_executable(Assisi-GameEditor)
Assisi_apply_defaults(Assisi-GameEditor)
set_target_properties(Assisi-GameEditor PROPERTIES OUTPUT_NAME "${GAME_EXECUTABLE_NAME}Editor")
target_compile_definitions(Assisi-GameEditor PRIVATE EXECUTABLE_NAME="${GAME_EXECUTABLE_NAME}Editor")
target_sources(Assisi-GameEditor PRIVATE "launch/EditorMain.cpp")
target_link_libraries(Assisi-GameEditor PRIVATE Assisi-GameLib Assisi-Game-Systems Assisi-FirstPerson-Systems
                                                Assisi::Editor)

# Per-binary, for the reason stated above the INTERFACE library: an executable
# cannot be linked into, so its registrations arrive as objects.
foreach(_exe Assisi-Game Assisi-GameEditor)
  foreach(_systems Assisi-Game-Systems-Generated Assisi-FirstPerson-Systems-Generated)
    if (TARGET ${_systems})
      target_sources("${_exe}" PRIVATE $<TARGET_OBJECTS:${_systems}>)
    endif()
  endforeach()
  assisi_link_reflections("${_exe}")
endforeach()
# The editor cooks source files as it loads them; the game reads cooked ones.
assisi_link_asset_cook_steps(Assisi-GameEditor)

# --- Steam.
#
# TYPE YOUR GAME'S STEAM APP ID HERE to make it a Steam game; leave it empty for
# a game that does not use Steam. book/src/steam.md walks through getting one,
# and 480 is the test app every developer can use.
set(GAME_STEAM_APP_ID "")

if (GAME_STEAM_APP_ID)
  # A release refuses to start without Steam, so a ship build made without the
  # SDK would be a game that can never start. Stop here instead.
  if (CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT ASSISI_STEAMWORKS_ENABLED)
    message(FATAL_ERROR "This game has a Steam app id but the Steamworks SDK is not installed, so its release "
                        "build could never start. Install it with ./assisi steam-sdk <your download>; "
                        "book/src/steam.md explains.")
  endif()
  # Release builds are what players receive, and they require Steam: started
  # outside it they relaunch through it, and refuse to run without it.
  target_compile_definitions(Assisi-Game PRIVATE
    GAME_STEAM_APP_ID=${GAME_STEAM_APP_ID}
    $<$<CONFIG:Release>:GAME_STEAM_REQUIRED>)
  # Development runs tell Steam the app id through this file beside the game,
  # which also stops a run outside Steam from relaunching through it. Never in a
  # Release build: Valve says not to ship it, and staging never copies it.
  file(GENERATE OUTPUT "$<TARGET_FILE_DIR:Assisi-Game>/steam_appid.txt" CONTENT "${GAME_STEAM_APP_ID}\n"
       CONDITION $<NOT:$<CONFIG:Release>>)
endif()

# With the SDK, every binary that links the engine needs libsteam_api beside it.
# It is copied there from the developer's own SDK at build time, and the game and
# editor look for it only there, so no path on the build machine ends up in a
# binary a player runs.
if (ASSISI_STEAMWORKS_ENABLED)
  foreach(_exe Assisi-Game Assisi-GameEditor)
    if (NOT WIN32)
      set_target_properties("${_exe}" PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "$ORIGIN")
    endif()
    add_custom_command(TARGET "${_exe}" POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:Steamworks::steam_api>"
              "$<TARGET_FILE_DIR:${_exe}>"
      VERBATIM)
  endforeach()
endif()

# --- Crash dumps (Linux).
#
# crashpad_handler writes a crashed game's minidump. The game and the editor
# start it from beside themselves, where a player's copy has it too, so it is
# built there, with whichever of them is built, and with the C++ runtime inside
# it as the game has.
if (TARGET crashpad_handler)
  set_target_properties(crashpad_handler PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
  if (ASSISI_HAVE_STATIC_LIBSTDCXX)
    target_link_options(crashpad_handler PRIVATE -static-libstdc++ -static-libgcc)
  endif()
  # Stripped as the game is: the vendored code carries its own debug info.
  target_link_options(crashpad_handler PRIVATE $<$<CONFIG:Release>:-s>)
  foreach(_exe Assisi-Game Assisi-GameEditor)
    add_dependencies("${_exe}" crashpad_handler)
  endforeach()
endif()

if (ASSISI_BUILD_TESTS)
  add_subdirectory(tests)
endif()

# A refused start has to reach the exit code. Driven as a real process because
# that is the whole claim — `StartupFailed()` returning true is not the property
# anyone depends on, `$?` being non-zero is, and only main() joins the two.
#
# `--connect` at a name the transport will not resolve is the cheapest of the
# five refusal paths to reach: NetTransport::Connect takes IP literals only, so
# this fails inside NetSession::Join, synchronously, during OnStart — no peer to
# stand up, no port to bind, no timeout to wait out, and nothing about it varies
# with the machine. WILL_FAIL asserts the non-zero exit.
if (ASSISI_BUILD_TESTS)
  add_test(NAME GameEditorRefusedStart
    COMMAND Assisi-GameEditor --connect not-an-ip:27015 --ticks 1
    WORKING_DIRECTORY "$<TARGET_FILE_DIR:Assisi-GameEditor>"
  )
  set_tests_properties(GameEditorRefusedStart PROPERTIES WILL_FAIL TRUE)
endif()

# Every level drawn by the editor under the Vulkan validation layer, failing on
# any error the layer reports and on a picture that differs from the one last
# accepted on this GPU. Labelled gpu, which ./assisi test leaves out unless asked
# with --gpu: each opens a window, and the accepted pictures live on this
# machine alone, under out/golden, so a fresh clone accepts its first run.
# RESOURCE_LOCK keeps them one at a time, since they share the one GPU and a
# window per test.
if (ASSISI_BUILD_TESTS)
  # Frames before the picture: pipelines compiled, textures uploaded, shadow
  # cascades drawn and automatic exposure settled.
  set(_gpu_warmup_frames 30)
  # Frames measured before the picture, which the capture needs at least one of.
  set(_gpu_frames 5)
  # Small enough that thirty levels take seconds, big enough to see a change.
  set(_gpu_size 640x360)
  # A level that never reaches its picture fails rather than hanging the run.
  set(_gpu_timeout_seconds 300)
  set(_gpu_dir "${CMAKE_CURRENT_BINARY_DIR}/gpu")
  # Every option at its default, whatever the developer's own options.json says.
  file(WRITE "${_gpu_dir}/options.json" "{}\n")
  file(GLOB _gpu_levels CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/assets/levels/*.alvl")
  foreach (_level IN LISTS _gpu_levels)
    cmake_path(GET _level STEM _name)
    # Without the editor's overlays: the picture is the game's, and the overlays'
    # thin lines move a pixel between builds that round their ends differently.
    add_test(NAME Gpu-${_name}
      COMMAND Assisi-GameEditor -l "levels/${_name}.alvl" --no-editor-visuals --vulkan-validation
              --capture ${_gpu_frames} --capture-warmup ${_gpu_warmup_frames} --capture-size ${_gpu_size}
              --capture-options "${_gpu_dir}/options.json"
              --capture-image "${_gpu_dir}/${_name}.png"
              --capture-golden "${CMAKE_SOURCE_DIR}/out/golden"
      WORKING_DIRECTORY "$<TARGET_FILE_DIR:Assisi-GameEditor>"
    )
    set_tests_properties(Gpu-${_name} PROPERTIES LABELS gpu RESOURCE_LOCK gpu TIMEOUT ${_gpu_timeout_seconds})
  endforeach()

  # Levels pictured again with 4x multisampling, which only it draws: cutout
  # edges smoothed by alpha-to-coverage, ground whose lit pass must find its own
  # depth in every sample, with one material and with many, trees drawn from a
  # list by commands the GPU writes, and water blended
  # into every sample with its coloured second output. Their accepted pictures are kept apart
  # from the default run's, which are named after the same levels.
  file(WRITE "${_gpu_dir}/msaa.json" "{\"antiAliasing\": {\"mode\": \"msaa\", \"msaaSamples\": 4}}\n")
  foreach (_name IN ITEMS FoliageCheck GroundCheck PlacedCheck TerrainCheck WaterCheck)
    add_test(NAME Gpu-${_name}-Msaa
      COMMAND Assisi-GameEditor -l "levels/${_name}.alvl" --no-editor-visuals --vulkan-validation
              --capture ${_gpu_frames} --capture-warmup ${_gpu_warmup_frames} --capture-size ${_gpu_size}
              --capture-options "${_gpu_dir}/msaa.json"
              --capture-image "${_gpu_dir}/${_name}-Msaa.png"
              --capture-golden "${CMAKE_SOURCE_DIR}/out/golden/msaa"
      WORKING_DIRECTORY "$<TARGET_FILE_DIR:Assisi-GameEditor>"
    )
    set_tests_properties(Gpu-${_name}-Msaa PROPERTIES LABELS gpu RESOURCE_LOCK gpu TIMEOUT ${_gpu_timeout_seconds})
  endforeach()

  # The empty level with every feature switched off and no editor overlays
  # records only the passes no frame can do without. A feature whose pass still
  # runs when it is off shows up here and nowhere else.
  file(WRITE "${_gpu_dir}/everything-off.json"
       "{\"ambientOcclusion\": {\"enabled\": false}, \"antiAliasing\": {\"mode\": \"none\"}, "
       "\"bloom\": {\"enabled\": false}, \"clouds\": {\"enabled\": false}, \"environment\": {\"enabled\": false}, "
       "\"fog\": {\"enabled\": false}, "
       "\"shadows\": {\"local\": {\"enabled\": false}, \"sun\": {\"enabled\": false}}}\n")
  # The base passes are the ones the frame's pass declarations mark base, which
  # the build writes out for each graph.
  add_test(NAME Gpu-BasePasses
    COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/scripts/check-passes.py"
            --report "${_gpu_dir}/base-passes.json"
            --expect-file "${CMAKE_BINARY_DIR}/generated/passes/app-base-passes.txt"
            --expect-file "${CMAKE_BINARY_DIR}/generated/passes/scene-base-passes.txt" --
            "$<TARGET_FILE:Assisi-GameEditor>" -l levels/PerfBlank.alvl --no-editor-visuals --vulkan-validation
            --capture ${_gpu_frames} --capture-warmup ${_gpu_warmup_frames} --capture-size ${_gpu_size}
            --capture-options "${_gpu_dir}/everything-off.json" --capture-passes
            --capture-out "${_gpu_dir}/base-passes.json"
    WORKING_DIRECTORY "$<TARGET_FILE_DIR:Assisi-GameEditor>"
  )
  set_tests_properties(Gpu-BasePasses PROPERTIES LABELS gpu RESOURCE_LOCK gpu TIMEOUT ${_gpu_timeout_seconds})
endif()

# The Game target boots, steps, and exits on its own. Headless because a build
# machine has no display, and tick-limited because a windowed run ends when
# somebody closes the window. What it proves is that the no-editor link is a real
# program: it resolves, brings the world up, and returns 0.
if (ASSISI_BUILD_TESTS)
  # Builds Game before anything that runs or scans it. Game is out of the default
  # build, so without this a tree built for the editor would test whatever Game
  # binary an earlier build left behind — passing or failing on code that is no
  # longer the source. A no-op when Game is current. Every test that needs it
  # carries the `game` label, so `ctest -LE game` leaves Game out entirely.
  #
  # The cook and pack tools come with it: every game test reads a package they
  # made, and the pack tool is out of the default build too.
  add_test(NAME GameBuilt
    COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}"
            --target Assisi-Game Assisi-Cook-Tool Assisi-Pack-Tool
  )
  set_tests_properties(GameBuilt PROPERTIES
    FIXTURES_SETUP GameBinary
    LABELS game)
endif()

# --- The game reads a package, and the configured startup scene decides whether
#     it starts at all.
#
# Two asset roots written here, each holding a config and nothing else of
# consequence, cooked and packed by the same tools a release uses. Purpose-built
# rather than the repository's own tree: the claim is about what the config
# names, and a package that holds every level would let a refusal pass by finding
# something else to open.
#
# Neither is named "assets", which is the one name DiscoverRoot would find on its
# own by walking up from the editor — a root that shadowed the real tree would
# change what the editor tests read.
if (ASSISI_BUILD_TESTS)
  set(_thin_root "${CMAKE_CURRENT_BINARY_DIR}/thin-root")
  set(_refused_root "${CMAKE_CURRENT_BINARY_DIR}/refused-root")

  # PerfBlank is a camera and nothing else: no meshes, no materials, no
  # blueprints, and an empty system list. A level with content would need that
  # content staged beside it, and a failure to stage it would look exactly like
  # the failure this test is looking for.
  file(COPY "${CMAKE_SOURCE_DIR}/assets/levels/PerfBlank.alvl"
            "${CMAKE_SOURCE_DIR}/assets/levels/PerfBlank.alvl.aast"
       DESTINATION "${_thin_root}/levels")

  # The same config in both roots but for the scene it names, so a difference in
  # outcome can only come from the scene. The sidecar gives the config an id to
  # be cooked under, and says it is a reflected document.
  foreach(_root_scene "${_thin_root}|levels/PerfBlank.alvl" "${_refused_root}|levels/Absent.alvl")
    string(REPLACE "|" ";" _root_scene "${_root_scene}")
    list(GET _root_scene 0 _root)
    list(GET _root_scene 1 _scene)
    file(WRITE "${_root}/config/game.json"
      "{\n"
      "  \"version\": 1,\n"
      "  \"type\": \"AppConfig\",\n"
      "  \"startupScene\": \"${_scene}\"\n"
      "}\n")
    file(WRITE "${_root}/config/game.json.aast"
      "{\n"
      "  \"guid\": \"7d3c1f0e-2b4a-4c8d-9e6f-1a2b3c4d5e6f\",\n"
      "  \"type\": \"AssetSidecar\",\n"
      "  \"uses\": [{ \"kind\": \"reflected\" }],\n"
      "  \"version\": 1\n"
      "}\n")
  endforeach()

  # Cooked and packed as tests rather than at configure time, because the tools
  # that do it are built by GameBuilt. lz4, so every boot below also decompresses.
  foreach(_name thin refused)
    add_test(NAME Game-${_name}-Cooked
      COMMAND Assisi-Cook-Tool --source "${CMAKE_CURRENT_BINARY_DIR}/${_name}-root"
                               --out "${CMAKE_CURRENT_BINARY_DIR}/${_name}-cooked" --texture-tier fast
    )
    set_tests_properties(Game-${_name}-Cooked PROPERTIES
      FIXTURES_REQUIRED GameBinary
      FIXTURES_SETUP ${_name}Cooked
      LABELS game)

    add_test(NAME Game-${_name}-Packed
      COMMAND Assisi-Pack-Tool --cooked "${CMAKE_CURRENT_BINARY_DIR}/${_name}-cooked"
                               --out "${CMAKE_CURRENT_BINARY_DIR}/${_name}.pak" --compress lz4
    )
    set_tests_properties(Game-${_name}-Packed PROPERTIES
      FIXTURES_REQUIRED "GameBinary;${_name}Cooked"
      FIXTURES_SETUP ${_name}Pak
      LABELS game)
  endforeach()

  # A copy of the game with the thin package beside it under the default name,
  # and one with no package at all. Copies, so these read the path a shipped build
  # reads without the developer's own package beside the real executable getting
  # in the way — and they work whether or not overrides are compiled in.
  set(_staged "${CMAKE_CURRENT_BINARY_DIR}/staged")
  set(_unstaged "${CMAKE_CURRENT_BINARY_DIR}/unstaged")
  set(_stage_script "${CMAKE_CURRENT_SOURCE_DIR}/cmake/StageGame.cmake")
  # What goes beside the game. A game built with the SDK needs the Steam library
  # there to start at all.
  set(_stage_beside "")
  if (ASSISI_STEAMWORKS_ENABLED)
    set(_stage_beside "-DSTEAM_LIB=$<TARGET_FILE:Steamworks::steam_api>")
  endif()
  # A player's copy carries the program that writes its crash dumps, so the
  # staged one does too.
  if (TARGET crashpad_handler)
    list(APPEND _stage_beside "-DCRASH_HANDLER=$<TARGET_FILE:crashpad_handler>")
  endif()
  add_test(NAME Game-Staged
    COMMAND "${CMAKE_COMMAND}" "-DGAME=$<TARGET_FILE:Assisi-Game>" "-DDIR=${_staged}"
            "-DPAK=${CMAKE_CURRENT_BINARY_DIR}/thin.pak" ${_stage_beside} -P "${_stage_script}"
  )
  set_tests_properties(Game-Staged PROPERTIES
    FIXTURES_REQUIRED "GameBinary;thinPak"
    FIXTURES_SETUP StagedGame
    LABELS game)
  add_test(NAME Game-Unstaged
    COMMAND "${CMAKE_COMMAND}" "-DGAME=$<TARGET_FILE:Assisi-Game>" "-DDIR=${_unstaged}" ${_stage_beside}
            -P "${_stage_script}"
  )

  # What a player receives carries the Steam library and never steam_appid.txt,
  # which only development runs use and Valve says never to ship.
  if (ASSISI_STEAMWORKS_ENABLED)
    add_test(NAME GameStagedCarriesSteam
      COMMAND Python3::Interpreter -c
              "import os,sys; d=sys.argv[1]; sys.exit(0 if os.path.isfile(os.path.join(d, sys.argv[2])) and not os.path.exists(os.path.join(d, 'steam_appid.txt')) else 1)"
              "${_staged}" "$<TARGET_FILE_NAME:Steamworks::steam_api>"
    )
    set_tests_properties(GameStagedCarriesSteam PROPERTIES
      FIXTURES_REQUIRED StagedGame
      LABELS game)
  endif()
  set_tests_properties(Game-Unstaged PROPERTIES
    FIXTURES_REQUIRED GameBinary
    FIXTURES_SETUP UnstagedGame
    LABELS game)

  # The Game target boots, steps, and exits on its own from the package beside it.
  # Headless because a build machine has no display, and tick-limited because a
  # windowed run ends when somebody closes the window. What it proves is that the
  # no-editor link is a real program that reads what a release ships: it resolves,
  # brings the world up, and returns 0. It is also the positive control for every
  # refusal below — without it a refusal passes whenever the game fails for any
  # reason at all.
  add_test(NAME GameBoots
    COMMAND "${_staged}/$<TARGET_FILE_NAME:Assisi-Game>" --headless --ticks 1
    WORKING_DIRECTORY "${_staged}"
  )
  # A game that never reaches its tick limit would otherwise hang the suite
  # rather than fail it. ASSISI_PAK cleared, so a developer's own setting cannot
  # stand in for the default path.
  set_tests_properties(GameBoots PROPERTIES
    ENVIRONMENT "ASSISI_PAK="
    FIXTURES_REQUIRED StagedGame
    LABELS game
    TIMEOUT 60)

  # No package beside the game: it refuses rather than opening an empty world or
  # reading loose files, and the exit code says so.
  add_test(NAME GameRefusesMissingPak
    COMMAND "${_unstaged}/$<TARGET_FILE_NAME:Assisi-Game>" --headless --ticks 1
    WORKING_DIRECTORY "${_unstaged}"
  )
  set_tests_properties(GameRefusesMissingPak PROPERTIES
    ENVIRONMENT "ASSISI_PAK="
    FIXTURES_REQUIRED UnstagedGame
    LABELS game
    WILL_FAIL TRUE
    TIMEOUT 60)

  if (ASSISI_PAK_OVERRIDES)
    # The same boot through --pak, which is how a developer runs a package that is
    # not beside the executable.
    add_test(NAME GameBootsFromNamedPak
      COMMAND Assisi-Game --headless --ticks 1 --pak "${CMAKE_CURRENT_BINARY_DIR}/thin.pak"
      WORKING_DIRECTORY "$<TARGET_FILE_DIR:Assisi-Game>"
    )
    set_tests_properties(GameBootsFromNamedPak PROPERTIES
      FIXTURES_REQUIRED "GameBinary;thinPak"
      LABELS game
      TIMEOUT 60)

    # The claim a startup scene carries: one that is not in the package stops the
    # game and reaches the exit code. Driven as a real process because that is the
    # whole property — a refusal that logs and exits 0 is indistinguishable to
    # anything that launches this from a game the player quit.
    add_test(NAME GameRefusesMissingStartupScene
      COMMAND Assisi-Game --headless --ticks 1
      WORKING_DIRECTORY "$<TARGET_FILE_DIR:Assisi-Game>"
    )
    set_tests_properties(GameRefusesMissingStartupScene PROPERTIES
      ENVIRONMENT "ASSISI_PAK=${CMAKE_CURRENT_BINARY_DIR}/refused.pak"
      FIXTURES_REQUIRED "GameBinary;refusedPak"
      LABELS game
      WILL_FAIL TRUE
      TIMEOUT 60)
  endif()
endif()

# The same exclusion as the symbol scans below, asserted against the link graph
# instead of the built binary — so it holds on the presets a scan cannot read: a
# Release link strips the symbol table away, and MSVC has no nm. It also fails
# at configure time, before anything is compiled.
include("${CMAKE_SOURCE_DIR}/cmake/AssisiLinkGuard.cmake")
assisi_assert_link_excludes(Assisi-Game
    Assisi-Editor
    Assisi::Editor
    Assisi-Debug
    Assisi::Debug
    Assisi-ImGui
    imgui::imgui
    implot::implot
    imguizmo::imguizmo
    Assisi-Cook
    Assisi::Cook
    Assisi-GeometryImport
    Assisi::GeometryImport
    Assisi-ImageImport
    Assisi::ImageImport
    Assisi-FontImport
    Assisi::FontImport
    Assisi-MondrianImport
    Assisi::MondrianImport
    freetype
    Freetype::Freetype
    fastgltf::fastgltf
)

# --- What the Game binary is not allowed to contain.
#
# The editor is kept out by not linking it, and these are what prove the link
# stayed that way. A runtime flag would be checkable by reading the code; a link
# is only checkable by looking at what came out, because the way this regresses
# is somebody adding an include that drags a library back in, which changes no
# behaviour anyone would notice until a player unpacks a level editor.
#
# The scanner lives in scripts/ and is exercised by its own test below: the
# failure that matters is a scan which cannot run reporting success, and that
# case cannot be reached from here because it needs an nm that does not work.
if (ASSISI_BUILD_TESTS)
  set(_symbol_scanner "${CMAKE_SOURCE_DIR}/scripts/check-symbols.py")

  # Must equal SKIP_EXIT_CODE in check-symbols.py. A scan that could not run is
  # neither a pass nor a failure, and calling it either would be a lie — the
  # stripped Release binary has no symbol table at all.
  set(_symbol_scan_skip_code 77)

  # CMake knows the toolchain's nm; the bare name is the fallback for generators
  # that do not set it.
  set(_symbol_scan_nm "nm")
  if (CMAKE_NM)
    set(_symbol_scan_nm "${CMAKE_NM}")
  endif()

  # Namespaces and libraries rather than individual functions: what is excluded
  # is the whole of each, so a member added later is caught without this list
  # being touched. The overlay passes and the capture panel are inside
  # Assisi::Editor after moving there, so they need no entry of their own.
  set(_editor_symbols
    --forbid "Assisi::Editor::"
    --forbid "Assisi::Debug::"
    --forbid "ImGui::"
    --forbid "ImGui_Impl"
    --forbid "ImPlot"
    --forbid "ImGuizmo"
  )

  add_test(NAME GameLinksNoEditor
    COMMAND Python3::Interpreter "${_symbol_scanner}"
            --binary "$<TARGET_FILE:Assisi-Game>"
            --nm "${_symbol_scan_nm}"
            ${_editor_symbols}
  )
  set_tests_properties(GameLinksNoEditor PROPERTIES
    FIXTURES_REQUIRED GameBinary
    LABELS game
    SKIP_RETURN_CODE ${_symbol_scan_skip_code})

  # The positive control. GameEditor contains every one of those symbols by
  # design, so this scan must fail — and if it ever passes, the scanner has gone
  # blind (a demangler that stopped demangling, an nm whose output format moved)
  # and GameLinksNoEditor above is passing for the wrong reason.
  add_test(NAME GameEditorCarriesEditor
    COMMAND Python3::Interpreter "${_symbol_scanner}"
            --binary "$<TARGET_FILE:Assisi-GameEditor>"
            --nm "${_symbol_scan_nm}"
            ${_editor_symbols}
  )
  set_tests_properties(GameEditorCarriesEditor PROPERTIES
    WILL_FAIL TRUE
    SKIP_RETURN_CODE ${_symbol_scan_skip_code})

  # The game reads cooked content from its package and nothing else, so nothing
  # that reads or decodes source content belongs in it: not the sidecar index, not
  # a loose-file reader, not an importer or decoder, not the cook. One of
  # these appearing means a game that could quietly read files beside it, or
  # carries a pipeline it never runs.
  set(_source_pipeline_symbols
    --forbid "Assisi::Core::AssetDatabase"
    --forbid "Assisi::Core::LooseFileProvider"
    --forbid "Assisi::Core::ReadTextConfig"
    --forbid "Assisi::Runtime::SceneSerializer::ReadTextDocument"
    --forbid "Assisi::Editor::SourceAssetSource"
    --forbid "fastgltf::"
    --forbid "Assisi::Geometry::ImportMesh"
    --forbid "Assisi::Image::DecodeImage"
    --forbid "Assisi::Mondrian::Import::"
    --forbid "Assisi::Sigil::Compile::"
    --forbid "Assisi::Runtime::Import::"
    --forbid "FT_Init_FreeType"
    --forbid "Assisi::Cook::"
  )

  add_test(NAME GameLinksNoAssetDatabase
    COMMAND Python3::Interpreter "${_symbol_scanner}"
            --binary "$<TARGET_FILE:Assisi-Game>"
            --nm "${_symbol_scan_nm}"
            ${_source_pipeline_symbols}
  )
  set_tests_properties(GameLinksNoAssetDatabase PROPERTIES
    FIXTURES_REQUIRED GameBinary
    LABELS game
    SKIP_RETURN_CODE ${_symbol_scan_skip_code})

  # The positive control, as above: the editor reads source content, so it
  # carries these, and a scan that finds none of them has gone blind.
  add_test(NAME GameEditorCarriesSourcePipeline
    COMMAND Python3::Interpreter "${_symbol_scanner}"
            --binary "$<TARGET_FILE:Assisi-GameEditor>"
            --nm "${_symbol_scan_nm}"
            ${_source_pipeline_symbols}
  )
  set_tests_properties(GameEditorCarriesSourcePipeline PROPERTIES
    WILL_FAIL TRUE
    SKIP_RETURN_CODE ${_symbol_scan_skip_code})

  # The shared libraries the game asks a player's machine for: glibc and its
  # loader, which every Linux system has, and nothing else. The C++ runtime is
  # linked in, and the networking crypto is a static libsodium. The Vulkan loader
  # and the windowing libraries are not in the list because they are opened at
  # run time rather than linked, and they come with the graphics driver.
  #
  # libpthread and libdl are glibc too. Before 2.34 they are separate libraries
  # a threaded program links, and every later glibc still ships them, empty, so
  # a game built against an older one still starts.
  if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_dependency_checker "${CMAKE_SOURCE_DIR}/scripts/check-dependencies.py")
    set(_dependency_readelf "readelf")
    if (CMAKE_READELF)
      set(_dependency_readelf "${CMAKE_READELF}")
    endif()
    set(_system_libraries
      --allow libc.so.6
      --allow libm.so.6
      --allow libpthread.so.0
      --allow libdl.so.2
      --allow ld-linux-x86-64.so.2
    )
    # The Steam library ships beside the game, so it is the one dependency
    # allowed past glibc — and only in a build made with the SDK.
    set(_steam_library "")
    if (ASSISI_STEAMWORKS_ENABLED)
      set(_steam_library --allow libsteam_api.so)
    endif()

    # The ceiling goes on this check only. The control below is about the library
    # list, and a ceiling there would let it fail for the wrong reason.
    set(_glibc_ceiling "")
    if (ASSISI_GLIBC_CEILING)
      set(_glibc_ceiling --max-glibc "${ASSISI_GLIBC_CEILING}")
    endif()

    add_test(NAME GameNeedsOnlySystemLibraries
      COMMAND Python3::Interpreter "${_dependency_checker}"
              --binary "$<TARGET_FILE:Assisi-Game>"
              --readelf "${_dependency_readelf}"
              ${_system_libraries}
              ${_steam_library}
              ${_glibc_ceiling}
    )
    set_tests_properties(GameNeedsOnlySystemLibraries PROPERTIES
      FIXTURES_REQUIRED GameBinary
      LABELS game
      SKIP_RETURN_CODE ${_symbol_scan_skip_code})

    # The program that writes the game's crash dumps ships beside it, so it is
    # held to the same list. It has no Steam to load.
    if (TARGET crashpad_handler)
      add_test(NAME CrashHandlerNeedsOnlySystemLibraries
        COMMAND Python3::Interpreter "${_dependency_checker}"
                --binary "$<TARGET_FILE:crashpad_handler>"
                --readelf "${_dependency_readelf}"
                ${_system_libraries}
                ${_glibc_ceiling}
      )
      set_tests_properties(CrashHandlerNeedsOnlySystemLibraries PROPERTIES
        FIXTURES_REQUIRED GameBinary
        LABELS game
        SKIP_RETURN_CODE ${_symbol_scan_skip_code})
    endif()

    # The positive control: the same game against a list that leaves out libc,
    # which every dynamically linked Linux program needs, so the check must
    # refuse it. If it ever passes, the checker has stopped reading the dynamic
    # section and the test above passes for the wrong reason. The game rather than
    # the editor, because whether the editor links the C++ runtime shared depends
    # on the toolchain: the Steam Runtime's GCC links it statically by default.
    add_test(NAME GameDependencyCheckSeesLibc
      COMMAND Python3::Interpreter "${_dependency_checker}"
              --binary "$<TARGET_FILE:Assisi-Game>"
              --readelf "${_dependency_readelf}"
              --allow libm.so.6
              --allow libpthread.so.0
              --allow libdl.so.2
              --allow ld-linux-x86-64.so.2
              ${_steam_library}
    )
    set_tests_properties(GameDependencyCheckSeesLibc PROPERTIES
      FIXTURES_REQUIRED GameBinary
      LABELS game
      WILL_FAIL TRUE
      SKIP_RETURN_CODE ${_symbol_scan_skip_code})

    # The same control for the Steam library: without its allowance the check
    # must refuse a game built with the SDK, or the allowance above proves
    # nothing — the library could have dropped out of the link unnoticed.
    if (ASSISI_STEAMWORKS_ENABLED)
      add_test(NAME GameDependencyCheckSeesSteam
        COMMAND Python3::Interpreter "${_dependency_checker}"
                --binary "$<TARGET_FILE:Assisi-Game>"
                --readelf "${_dependency_readelf}"
                ${_system_libraries}
      )
      set_tests_properties(GameDependencyCheckSeesSteam PROPERTIES
        FIXTURES_REQUIRED GameBinary
        LABELS game
        WILL_FAIL TRUE
        SKIP_RETURN_CODE ${_symbol_scan_skip_code})
    endif()
  endif()

  # Registered beside the scans they underwrite rather than in a directory of
  # their own: the scanners exist for them, and a matcher that silently stopped
  # matching would make every one of them pass.
  #
  # Linux only, like the scans: they fake nm, readelf, podman and docker with
  # shell scripts, which Windows cannot run, and the Steam Runtime helper refuses
  # any other host before it reaches what its tests check.
  if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME check-symbols
      COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/scripts/tests/test_check_symbols.py")
    add_test(NAME check-dependencies
      COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/scripts/tests/test_check_dependencies.py")

    # The Steam Runtime helper, with podman and docker faked: it starts no
    # container, so it runs on every Linux machine.
    add_test(NAME steamrt
      COMMAND Python3::Interpreter "${CMAKE_SOURCE_DIR}/scripts/tests/test_steamrt.py")
  endif()
endif()

# The source asset tree is the only one. Nothing is staged beside the executable,
# so a directory named "assets" there can only be a leftover from a build that
# predates that — and AssetSystem::DiscoverRoot walks upward from the executable,
# so a leftover is found first and shadows the real tree. Removing it at configure
# time is what stops such a build from silently reading assets nobody is editing.
file(REMOVE_RECURSE "${CMAKE_CURRENT_BINARY_DIR}/assets")

# --- Vulkan shaders: compile GLSL -> SPIR-V at build time.
#
# One target for both executables. The compiled .spv lands in the shared source
# asset tree, so two targets each owning a copy of these commands would be two
# rules writing one file — which ninja rejects outright when it notices, and
# which races when it does not.
#
# The copy into place is its own OUTPUT-tracked custom command per shader,
# depending on that shader's compiled .spv — NOT a POST_BUILD hook. A POST_BUILD
# hook only re-runs when the executable itself relinks, which a shader-only edit
# never triggers (no C++ source changed), so ninja would silently skip copying
# the freshly compiled SPIR-V and the app would keep running a stale shader.
#
# Auto-discovered — a new .vert/.frag/.comp under assets/shaders/ just needs the
# file created, no CMakeLists.txt edit. A .glsl file is a piece another shader
# #includes, never compiled on its own.
file(GLOB_RECURSE _vk_shader_sources
    CONFIGURE_DEPENDS
    LIST_DIRECTORIES false
    "${CMAKE_SOURCE_DIR}/assets/*.vert"
    "${CMAKE_SOURCE_DIR}/assets/*.frag"
    "${CMAKE_SOURCE_DIR}/assets/*.comp"
)

set(_shader_outputs "")

# Names this build directory, so concurrent builds of two presets write to
# different temporaries on their way into the shared asset tree.
get_filename_component(_assisi_build_id "${CMAKE_BINARY_DIR}" NAME)

# Compiles one GLSL source to SPIR-V, landing it beside its source in the asset
# tree.
#
# _shader_in   absolute path to the .vert/.frag/.comp
# _spv_rel     where the .spv lands, relative to assets/ — normally
#              "<source>.spv", and "<source>.<variant>.spv" for a variant built
#              from the same source with different defines
# ARGN         preprocessor defines for this build of the shader
#
# A shader keeps its path relative to assets/ (e.g. shaders/mesh.vert or
# editor/shaders/outline_edge.frag) through compilation, so editor-only shaders
# live under assets/editor/ and still resolve by their virtual path.
# Intermediate names in the binary dir flatten the slashes to stay unique and
# path-safe.
function(assisi_compile_shader _shader_in _spv_rel)
    set(_defines "")
    foreach(_define ${ARGN})
        list(APPEND _defines "-D${_define}")
    endforeach()

    get_filename_component(_spv_rel_dir "${_spv_rel}" DIRECTORY)
    string(REPLACE "/" "_" _shader_flat "${_spv_rel}")
    set(_shader_out "${CMAKE_CURRENT_BINARY_DIR}/${_shader_flat}")
    # The depfile names every file the source #includes, so editing one of the
    # .glsl pieces a shader is assembled from rebuilds it; DEPENDS alone would
    # see only the top-level source.
    set(_shader_dep "${_shader_out}.d")
    add_custom_command(
        OUTPUT "${_shader_out}"
        COMMAND $<TARGET_FILE:glslang-standalone> --target-env vulkan1.3 ${_defines} --depfile "${_shader_dep}"
                "${_shader_in}" -o "${_shader_out}"
        DEPENDS "${_shader_in}" glslang-standalone
        DEPFILE "${_shader_dep}"
        COMMENT "Compiling ${_spv_rel}"
        VERBATIM
    )

    # Compiled .spv lands beside its GLSL source in the asset tree, so it resolves
    # through Core::AssetSystem exactly like every other asset. The compile above
    # writes the binary dir instead of landing here directly because glslang's
    # depfile names its -o path as the target, and ninja rejects a depfile whose
    # target is not the command's own OUTPUT.
    #
    # Every preset shares this destination, so the write goes to a temporary
    # named for this build directory and is then renamed into place: rename is
    # atomic within a filesystem, and the temporary sits in the destination
    # directory to guarantee it is the same one. Two presets building the same
    # shader at once therefore cannot leave a half-written .spv for the app to
    # load.
    set(_shader_final "${CMAKE_SOURCE_DIR}/assets/${_spv_rel}")
    set(_shader_tmp "${_shader_final}.${_assisi_build_id}.tmp")
    add_custom_command(
        OUTPUT "${_shader_final}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_SOURCE_DIR}/assets/${_spv_rel_dir}"
        COMMAND ${CMAKE_COMMAND} -E copy "${_shader_out}" "${_shader_tmp}"
        COMMAND ${CMAKE_COMMAND} -E rename "${_shader_tmp}" "${_shader_final}"
        DEPENDS "${_shader_out}"
        COMMENT "Staging ${_spv_rel}"
        VERBATIM
    )
    set(_outputs ${_shader_outputs})
    list(APPEND _outputs "${_shader_final}")
    set(_shader_outputs "${_outputs}" PARENT_SCOPE)
endfunction()

foreach(_shader_in ${_vk_shader_sources})
    file(RELATIVE_PATH _shader_rel "${CMAKE_SOURCE_DIR}/assets" "${_shader_in}")
    assisi_compile_shader("${_shader_in}" "${_shader_rel}.spv")
endforeach()

# Shader variants: the same source compiled again with a define, landing beside
# the base .spv as <source>.<variant>.spv. The mesh pass needs mesh.frag for
# see-through surfaces too: alpha fades the diffuse light, written for
# premultiplied blending.
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/mesh.frag" "shaders/mesh.frag.blended.spv"
    ASSISI_ALPHA_BLEND)

# Ground from a heightmap is lit as a mesh is, with its normal read from the
# heights; its vertices are placed once more for the prepass and the shadows.
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/mesh.frag" "shaders/mesh.frag.terrain.spv"
    ASSISI_TERRAIN)
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/mesh.frag" "shaders/mesh.frag.terrain.kept.spv"
    ASSISI_TERRAIN ASSISI_GROUND_KEPT)
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/terrain.vert" "shaders/terrain.vert.depth.spv"
    ASSISI_DEPTH_ONLY)
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/terrain.vert" "shaders/terrain.vert.shadow.spv"
    ASSISI_SHADOW)
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/terrain_picture.comp"
    "shaders/terrain_picture.comp.mip.spv" ASSISI_MIP)

# An impostor's card in the prepass, in a sun shadow map, and lit as a mesh is
# with its surface read from a photo.
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/mesh.frag" "shaders/mesh.frag.impostor.spv"
    ASSISI_IMPOSTOR)
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/impostor.vert" "shaders/impostor.vert.depth.spv"
    ASSISI_DEPTH_ONLY)
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/impostor.vert" "shaders/impostor.vert.shadow.spv"
    ASSISI_SHADOW)
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/impostor_depth.frag" "shaders/impostor_depth.frag.shadow.spv"
    ASSISI_SHADOW)

# The shadow depth stage the same way round: the base build reads position only
# and has no fragment stage, and this one carries the UV and material row that
# shadow_depth.frag alpha-tests against.
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/shadow_depth.vert"
    "shaders/shadow_depth.vert.masked.spv" ASSISI_ALPHA_MASK)

# The depth prepass, and the lit pass that draws over it. These three declare
# their position invariant so the lit pass's depth matches the prepass's to the
# bit; the plain mesh.vert build draws the see-through surfaces.
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/mesh.vert"
    "shaders/mesh.vert.depth.spv" ASSISI_DEPTH_ONLY)
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/mesh.vert"
    "shaders/mesh.vert.depth.masked.spv" ASSISI_DEPTH_ONLY ASSISI_ALPHA_MASK)
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/mesh.vert"
    "shaders/mesh.vert.invariant.spv" ASSISI_INVARIANT_POSITION)

# The scene-distance step every screen-space feature reads, for a multisampled
# depth buffer.
assisi_compile_shader("${CMAKE_SOURCE_DIR}/assets/shaders/scene_distance.frag"
    "shaders/scene_distance.frag.msaa.spv" ASSISI_MSAA_DEPTH)

add_custom_target(Assisi-VkShaders ALL DEPENDS ${_shader_outputs})
add_dependencies(Assisi-Game Assisi-VkShaders)
add_dependencies(Assisi-GameEditor Assisi-VkShaders)
