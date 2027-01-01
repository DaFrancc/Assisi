cmake_minimum_required(VERSION 3.28)

project(Assisi
  VERSION 0.1.0
  LANGUAGES C CXX
)

# ------------------------------------------------------------
# Global language policy
# ------------------------------------------------------------
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# No source here or in a fetched dependency is a C++ module. Scanning for them
# preprocesses every file a second time before it compiles, and the scanned
# compile carries -fmodules-ts, which ccache refuses, so no C++ file would ever
# be cached. Set before any target exists so the dependencies get it too.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Tooling (reflection/codegen can consume compile_commands.json later)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# MSVC debug info goes into each object file (/Z7), not a shared .pdb (/Zi).
# Every preset compiles through ccache, and ccache refuses /Zi outright — it
# counts the compile as an unsupported option and runs cl.exe uncached — so on
# CMake's default the debug and dev trees would never get a single cache hit.
# The linker still writes the .pdb a debugger reads; only the .obj files grow.
# Set here, before any target exists, so the fetched dependencies get it too.
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")

# The presets name ccache as the launcher, but a preset's cache variables reach
# a tree only when it is configured with that preset. Rebuilding re-runs CMake
# without them, so a tree configured before the presets named ccache would
# never compile through it. This gives such a tree the same launcher; a tree
# that already has one, from a preset or by hand, keeps it.
if (NOT CMAKE_CXX_COMPILER_LAUNCHER)
  find_program(ASSISI_CCACHE ccache)
  if (ASSISI_CCACHE)
    set(CMAKE_C_COMPILER_LAUNCHER "${ASSISI_CCACHE}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${ASSISI_CCACHE}")
  endif()
endif()

# mold links a debug executable of a few hundred megabytes in well under a
# second, where GNU ld takes five to seven, and every edit relinks several of
# them. Used wherever it is installed; without it the default linker runs.
if (NOT MSVC)
  include(CheckLinkerFlag)
  check_linker_flag(CXX "-fuse-ld=mold" ASSISI_HAS_MOLD)
  if (ASSISI_HAS_MOLD)
    add_link_options("-fuse-ld=mold")
  else()
    message(STATUS "mold not found: linking with the default linker, which is several times slower")
  endif()
endif()

# ------------------------------------------------------------
# Project-wide knobs (driven by presets/CI, not hand-edited cache)
# ------------------------------------------------------------
# ON by default, not just in the presets: a warning that only breaks CI is a
# warning that gets committed. Turning it off is a deliberate, local act
# (-DASSISI_WARNINGS_AS_ERRORS=OFF) for the rare case of bisecting through an
# old commit or building with a compiler whose new diagnostics we haven't met.
option(ASSISI_WARNINGS_AS_ERRORS "Treat warnings as errors" ON)

# A reflected C array field fails generation with a request to write std::array,
# which reflects the same way and behaves like every other value. OFF lets
# reflectgen reflect C arrays too.
option(ASSISI_FORBID_C_ARRAYS "Refuse reflected C array fields; std::array reflects the same way" ON)

# Precompiled headers for gcc and clang; see Assisi_precompile_headers. OFF
# builds every file from its own includes alone, which shows a missing one; the
# Steam Runtime build is always OFF, so every release build checks that.
if (MSVC)
  set(ASSISI_PRECOMPILE_HEADERS OFF)
else()
  option(ASSISI_PRECOMPILE_HEADERS "Precompile the standard library and third-party headers per target" ON)
endif()

# ccache refuses a file compiled against a precompiled header unless told the
# header's macros and timestamps cannot change its output, which holds here: it
# is rebuilt whenever what it includes changes. Set in the launcher so every
# build of the tree gets it, whichever ccache and whoever runs the build.
if (ASSISI_PRECOMPILE_HEADERS AND CMAKE_CXX_COMPILER_LAUNCHER MATCHES "ccache$")
  set(CMAKE_CXX_COMPILER_LAUNCHER
    "${CMAKE_COMMAND}" -E env "CCACHE_SLOPPINESS=pch_defines,time_macros" ${CMAKE_CXX_COMPILER_LAUNCHER})
endif()

# Sanitizers: primarily valuable on Linux; MSVC support is limited.
option(ASSISI_ENABLE_SANITIZERS "Enable sanitizers for this build" OFF)
set(ASSISI_SANITIZER_SET "address;undefined" CACHE STRING
    "Semicolon-separated list: address;undefined;thread (support varies)")

# Release performance knobs
option(ASSISI_ENABLE_FAST_MATH "Enable fast-math in Release" ON)

# Unit tests (pure-logic modules: ECS, asset-path, action-map, topo-sort).
option(ASSISI_BUILD_TESTS "Build unit tests" ON)

# Chiara, the performance/memory capture system.
# OFF on every configuration — debug, dev and ship alike — because capture is a
# decision independent of optimization level, and the build worth profiling is
# the optimized one. The `-chiara` presets and the `-c` make targets (gd-c,
# gs-c, …) turn it on; nothing else does.
option(ASSISI_ENABLE_CHIARA "Compile the Chiara capture system in" OFF)

# Debug-utils labels on the command list, so RenderDoc/Nsight show the engine's
# own pass names instead of a flat list of anonymous draws (Render/GpuMarker.hpp).
# Defaults to following Chiara, since the `-chiara` presets are the builds anyone
# profiles — but it is its own option because the two are independent: a plain
# Release build handed to RenderDoc still wants labels.
option(ASSISI_ENABLE_GPU_MARKERS "Emit GPU debug-utils markers for RenderDoc/Nsight" ${ASSISI_ENABLE_CHIARA})

# Assimp is the deferred multi-format catch-all mesh-import backend (FBX/OBJ/DAE/…).
# The runtime glTF path uses fastgltf; Assimp stays OFF so its heavy build doesn't
# tax every configure until a second format backend is actually wired. Flip this ON
# to fetch and build it (a future Geometry Assimp backend would then link it).
option(ASSISI_ENABLE_ASSIMP "Build the Assimp multi-format mesh-import backend" OFF)

# Whether the game accepts --pak and ASSISI_PAK to read a content package other
# than the one beside its executable. A development convenience, and off in
# Release: a shipped game that read any package a player named would run content
# that was never shipped. A signed package is what would make it safe to allow.
if (CMAKE_BUILD_TYPE STREQUAL "Release")
  set(_assisi_pak_overrides_default OFF)
else()
  set(_assisi_pak_overrides_default ON)
endif()
option(ASSISI_PAK_OVERRIDES "Let the game read a content package named on its command line" ${_assisi_pak_overrides_default})

# The oldest glibc the game promises to start on, which GameNeedsOnlySystemLibraries
# then holds it to. Empty everywhere but the gcc-ship-steamrt preset: a game built
# against this machine's glibc needs that glibc, and that is not a defect.
set(ASSISI_GLIBC_CEILING "" CACHE STRING "Newest glibc version the Game may need, e.g. 2.31; empty for no ceiling")

# The Steamworks SDK, when the developer has installed their own copy of it.
include("${CMAKE_SOURCE_DIR}/cmake/AssisiSteamworks.cmake")

# ------------------------------------------------------------
# Central interface targets
# ------------------------------------------------------------
add_library(Assisi-Options INTERFACE)
add_library(Assisi-Warnings INTERFACE)
add_library(Assisi-Sanitize INTERFACE)
add_library(Assisi-Perf INTERFACE)

add_library(Assisi::Options  ALIAS Assisi-Options)
add_library(Assisi::Warnings ALIAS Assisi-Warnings)
add_library(Assisi::Sanitize ALIAS Assisi-Sanitize)
add_library(Assisi::Perf     ALIAS Assisi-Perf)

function(Assisi_apply_defaults target_name)
  if (NOT TARGET "${target_name}")
    message(FATAL_ERROR "Assisi_apply_defaults: target '${target_name}' does not exist")
  endif()

  target_link_libraries("${target_name}"
    PUBLIC
      Assisi::Options
      Assisi::Warnings
      Assisi::Perf
      Assisi::Sanitize
  )

  # At the end of the calling directory, once the target has every library it
  # links, which decides what its precompiled header can hold.
  if (ASSISI_PRECOMPILE_HEADERS)
    cmake_language(EVAL CODE "cmake_language(DEFER CALL Assisi_precompile_headers [[${target_name}]])")
  endif()
endfunction()

# Every target whose headers @p target_name sees, directly or through another
# it links, ALIAS names resolved to the targets they name. A library another
# links privately reaches its users as $<LINK_ONLY:...>, without its headers.
function(Assisi_linked_targets target_name out_var)
  set(_pending "${target_name}")
  set(_found "")
  while (_pending)
    list(POP_FRONT _pending _name)
    if (NOT TARGET "${_name}")
      continue()
    endif()
    get_target_property(_aliased "${_name}" ALIASED_TARGET)
    if (_aliased)
      set(_name "${_aliased}")
    endif()
    if (_name IN_LIST _found)
      continue()
    endif()
    list(APPEND _found "${_name}")
    get_target_property(_interface "${_name}" INTERFACE_LINK_LIBRARIES)
    if (_interface)
      list(APPEND _pending ${_interface})
    endif()
    if (_name STREQUAL target_name)
      get_target_property(_direct "${_name}" LINK_LIBRARIES)
      if (_direct)
        list(APPEND _pending ${_direct})
      endif()
    endif()
  endwhile()
  set(${out_var} "${_found}" PARENT_SCOPE)
endfunction()

# Most of what a file here costs to compile is parsing the standard library,
# nlohmann/json, glm and doctest before it reaches a line of its own: about
# four seconds of a debug build's eight per file. A precompiled header parses
# them once per target instead. It holds only headers that never change, so an
# edit to the engine's own never rebuilds it.
#
# gcc and clang only: MSVC compiles through ccache, which cannot cache a file
# built against an MSVC precompiled header. A precompiled header also supplies
# its headers to files that forgot to include them, which the MSVC build, and a
# tree configured with ASSISI_PRECOMPILE_HEADERS off, still catches.
#
# A test's main.cpp configures doctest before including it, so it compiles
# without.
set(ASSISI_PRECOMPILED_STD
  <algorithm> <array> <chrono> <cmath> <cstddef> <cstdint> <cstring> <expected> <filesystem> <format>
  <fstream> <functional> <map> <memory> <mutex> <optional> <ostream> <set> <span> <sstream> <string>
  <string_view> <thread> <tuple> <type_traits> <unordered_map> <unordered_set> <utility> <variant> <vector>
)
function(Assisi_precompile_headers target_name)
  get_target_property(_type "${target_name}" TYPE)
  if (_type STREQUAL "INTERFACE_LIBRARY")
    return()
  endif()
  set(_headers ${ASSISI_PRECOMPILED_STD})
  Assisi_linked_targets("${target_name}" _linked)
  if ("Assisi-Core" IN_LIST _linked)
    list(APPEND _headers <nlohmann/json.hpp>)
  endif()
  # Through the engine's own header, which sets the macros glm has to see first.
  if ("Assisi-Math" IN_LIST _linked)
    list(APPEND _headers <Assisi/Math/GLM.hpp>)
  endif()
  get_target_property(_includes "${target_name}" INCLUDE_DIRECTORIES)
  if (_includes AND "${doctest_SOURCE_DIR}" IN_LIST _includes)
    list(APPEND _headers <doctest/doctest.h>)
  endif()
  list(TRANSFORM _headers PREPEND "$<$<COMPILE_LANGUAGE:CXX>:")
  list(TRANSFORM _headers APPEND ">")
  target_precompile_headers("${target_name}" PRIVATE ${_headers})

  get_target_property(_sources "${target_name}" SOURCES)
  foreach (_source IN LISTS _sources)
    if (_source MATCHES "(^|/)main\\.cpp$")
      set_source_files_properties("${_source}" TARGET_DIRECTORY "${target_name}"
        PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    endif()
  endforeach()
endfunction()

# Same as Assisi_apply_defaults, plus the handful of warnings that only doctest's
# macros produce. Use it for test executables instead of the plain version.
#
# Two diagnostics fire on essentially every assertion we write, from inside
# doctest rather than from our logic: TEST_CASE expands __COUNTER__ (a C2y
# extension under clang), doctest::Approx takes a double so comparing a float
# against Approx(1.f) promotes, and doctest pulls in <ciso646>, which libstdc++
# 16 #warns is non-standard since C++20. Marking doctest's headers SYSTEM does not
# help — the diagnostic is attributed to the expansion site, i.e. our .cpp.
#
# Applied per-source rather than to the target: Assisi::Warnings arrives as
# INTERFACE options, which land after a target's own options, so a target-level
# -Wno- would be re-enabled by the later -Wextra / -Wdouble-promotion.
function(Assisi_apply_test_defaults target_name)
  Assisi_apply_defaults("${target_name}")

  # By default doctest forward-declares std::basic_ostream instead of including
  # <ostream>, so stringifying a failed CHECK only compiles if something else in
  # the TU already dragged the real definition in. Under MSVC that is a coin
  # flip: <string_view>'s operator<< is a template, so an assertion comparing two
  # string_views instantiates it against the incomplete forward declaration and
  # the error lands inside <__msvc_string_view.hpp>. libc++ turns this option on
  # for itself and libstdc++ happens to include <ostream> anyway, which is why
  # only msvc-ship ever saw it. Asking doctest for the real headers is the
  # supported fix and costs one already-included header per test TU.
  target_compile_definitions("${target_name}" PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS)

  # Clang-only: gcc does not diagnose either case, so it needs no opt-out and
  # would only warn about an unrecognized option.
  if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    get_target_property(_test_sources "${target_name}" SOURCES)
    if (_test_sources)
      set_source_files_properties(${_test_sources}
        TARGET_DIRECTORY "${target_name}"
        PROPERTIES COMPILE_OPTIONS "-Wno-c2y-extensions;-Wno-double-promotion;-Wno-#warnings")
    endif()
  endif()

  # GCC-only, optimized configs only: -Warray-bounds mis-models an object made by
  # std::make_shared whose derived part holds a container, and reports the
  # container as "partly outside" an allocation of exactly the object's own size.
  # It fires from inside <bits/stl_vector.h>, attributed to our .cpp, and only
  # once inlining has run — which is why debug never sees it and ship does.
  #
  # Suppressed rather than worked around: the alternative is contorting a test
  # fixture (a shared_ptr-held Sink with a std::vector<std::string> member) to
  # dodge a diagnostic that is wrong about it. Scoped to test sources so a real
  # out-of-bounds in engine code is still an error.
  if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    get_target_property(_test_sources_gcc "${target_name}" SOURCES)
    if (_test_sources_gcc)
      set_source_files_properties(${_test_sources_gcc}
        TARGET_DIRECTORY "${target_name}"
        PROPERTIES COMPILE_OPTIONS "$<$<NOT:$<CONFIG:Debug>>:-Wno-array-bounds>")
    endif()
  endif()
endfunction()

# Registers a doctest executable with ctest as one test per source file that
# holds test cases, named <NAME>.<file stem>, so ctest runs a suite's files side
# by side instead of the whole suite as one long test. <NAME>.Other runs every
# case outside those files, so between them they run each case exactly once.
# PROPERTIES are set on every one of them, and each is labelled with the
# executable's target name, so `ctest -L` picks one suite's tests alone.
#
# Cases are picked by doctest's source-file filter, which matches the end of the
# path a case was compiled from. A file whose name ends another's would pick up
# that file's cases too, so configuring stops on one.
function(Assisi_add_doctest_tests target_name)
  cmake_parse_arguments(PARSE_ARGV 1 ARG "" "NAME" "PROPERTIES")
  get_target_property(_sources "${target_name}" SOURCES)
  get_target_property(_source_dir "${target_name}" SOURCE_DIR)
  set(_files "")
  set(_tests "")
  foreach (_source IN LISTS _sources)
    cmake_path(ABSOLUTE_PATH _source BASE_DIRECTORY "${_source_dir}" OUTPUT_VARIABLE _path)
    if (NOT _source MATCHES "\\.cpp$" OR NOT EXISTS "${_path}")
      continue()
    endif()
    file(STRINGS "${_path}" _cases REGEX "^[ \t]*(TEST_CASE|SCENARIO)" LIMIT_COUNT 1)
    if (NOT _cases)
      continue()
    endif()
    cmake_path(GET _path FILENAME _file)
    cmake_path(GET _path STEM _stem)
    foreach (_other IN LISTS _files)
      if (_file MATCHES "${_other}$" OR _other MATCHES "${_file}$")
        message(FATAL_ERROR "${target_name}: ${_file} and ${_other} end the same way, so doctest cannot "
                            "pick one's cases without the other's; rename one")
      endif()
    endforeach()
    list(APPEND _files "${_file}")
    add_test(NAME "${ARG_NAME}.${_stem}" COMMAND "${target_name}" "--source-file=*${_file}")
    list(APPEND _tests "${ARG_NAME}.${_stem}")
  endforeach()
  list(TRANSFORM _files PREPEND "*")
  list(JOIN _files "," _picked)
  add_test(NAME "${ARG_NAME}.Other" COMMAND "${target_name}" "--source-file-exclude=${_picked}")
  list(APPEND _tests "${ARG_NAME}.Other")
  if (ARG_PROPERTIES)
    set_tests_properties(${_tests} PROPERTIES ${ARG_PROPERTIES})
  endif()
  # Appended after PROPERTIES, which would replace it.
  set_property(TEST ${_tests} APPEND PROPERTY LABELS "${target_name}")
endfunction()


# ---- Baseline compile behavior (applies to targets only when Options are linked)
if (MSVC)
  target_compile_options(Assisi-Options INTERFACE
    /permissive-
    /Zc:__cplusplus
    /Zc:preprocessor
    /EHsc
    # Sources are UTF-8, as GCC and Clang assume; without this MSVC reads them in
    # the Windows code page and a literal like U'é' stops compiling.
    /utf-8
  )
  target_compile_definitions(Assisi-Options INTERFACE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
  )
else()
  target_compile_options(Assisi-Options INTERFACE
    -fno-omit-frame-pointer
  )
  # Jolt Physics is compiled with AVX2/F16C/FMA/LZCNT/TZCNT; MSVC enables
  # these implicitly on x64, but GCC/Clang require explicit -m flags. x86-only
  # flags — on other architectures (aarch64: NEON via Jolt's own detection)
  # they don't exist and would fail the configure. This sets the engine's x86
  # CPU baseline to Haswell (2013): older CPUs get SIGILL, by design.
  if (CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64|i[3-6]86)$")
    target_compile_options(Assisi-Options INTERFACE
      -mavx2
      -mf16c
      -mfma
      -mlzcnt
      -mbmi   # provides TZCNT
    )
  endif()
endif()

# ---- Warnings (always ON; warnings-as-errors is a separate switch)
if (MSVC)
  target_compile_options(Assisi-Warnings INTERFACE
    /W4
    /w14640   # implicit fallthrough
    /w14242   # possible data loss
    /w14254   # operator precedence
    /w14263   # override
    /w14265   # virtual dtor
    /w14287   # signed/unsigned mix
    /w14296   # always true/false
  )
  if (ASSISI_WARNINGS_AS_ERRORS)
    target_compile_options(Assisi-Warnings INTERFACE /WX)
  endif()
else()
  target_compile_options(Assisi-Warnings INTERFACE
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion
    -Wsign-conversion
    -Wundef
    -Wdouble-promotion
    -Wformat=2
  )
  if (ASSISI_WARNINGS_AS_ERRORS)
    target_compile_options(Assisi-Warnings INTERFACE -Werror)
  endif()
endif()

# ---- Perf knobs: enabled for optimized configs via generator expressions.
# Fast-math applies to dev (RelWithDebInfo) AND ship (Release) so both have
# the same FP semantics — a Release-only flag meant NaN bugs reproduced in dev
# but not ship and vice versa. Debug stays strict FP (it's also the sanitizer
# config). -fno-finite-math-only comes after -ffast-math (last flag wins) to
# opt back out of the NaN/Inf-never-happen assumption: the engine's non-finite
# guards (save-file validation, LightingSystem::SafeDirection) rely on
# isnan/isfinite, which finite-math-only folds to constant false — the guards
# would be dead code exactly in the configs that need them. The networking
# design assumes fast-math stays on (a reason lockstep was rejected), so the
# flag must not be dropped silently.
if (ASSISI_ENABLE_FAST_MATH)
  if (MSVC)
    # /fp:fast does not license MSVC to fold isnan/isfinite to false, so no
    # finite-math opt-out is needed.
    target_compile_options(Assisi-Perf INTERFACE
      $<$<CONFIG:Release,RelWithDebInfo>:/fp:fast>
    )
  else()
    target_compile_options(Assisi-Perf INTERFACE
      $<$<CONFIG:Release,RelWithDebInfo>:-ffast-math;-fno-finite-math-only>
    )
  endif()
endif()

# ---- Where the asset tree is, for tests that read committed levels directly.
# They cannot go through AssetSystem: its root is global and the blueprint and
# serializer cases repoint it at temporary directories, so a test reading the
# real tree through it would depend on the order doctest happens to run in.
# Every configuration gets this — the asset tree is the same one for all of them.
target_compile_definitions(Assisi-Options INTERFACE
  ASSISI_SOURCE_ASSET_ROOT="${CMAKE_SOURCE_DIR}/assets"
)

# ---- Release marker. NDEBUG cannot stand in for it — dev defines that too, and
# dev wants developer defaults. Read only by Logger.cpp, to pick the default
# minimum log level, so it is not on any header's ABI.
#
# Named for the configuration because that is all it can describe. It is true of
# everything built in a Release tree, the editor included, so it cannot say
# whether a given binary is the shipping one — that is a per-target property and
# the two executables come out of the same build directory. Anything that must
# change what a build *contains* belongs to a preset that builds only the game.
target_compile_definitions(Assisi-Options INTERFACE
  $<$<CONFIG:Release>:ASSISI_RELEASE_BUILD>
)

# ---- Sanitizers: enabled only when ASSISI_ENABLE_SANITIZERS=ON (via presets)
if (ASSISI_ENABLE_SANITIZERS)
  if (MSVC)
    target_compile_options(Assisi-Sanitize INTERFACE /fsanitize=address /Z7)
    target_link_options(Assisi-Sanitize INTERFACE /fsanitize=address)
  else()
    string(REPLACE ";" "," _assisi_san_list "${ASSISI_SANITIZER_SET}")
    set(_assisi_san_extra "")
    if (ASSISI_SANITIZER_SET MATCHES "undefined|vptr")
      # UBSan's vptr check needs typeinfo for every polymorphic type it sees,
      # but Jolt builds itself with -fno-rtti (its Build/CMakeLists.txt), so
      # anything touching JPH:: classes fails to link with "undefined
      # reference to typeinfo for JPH::Shape". Dropping vptr is the documented
      # remedy for linking against non-RTTI code; the rest of UBSan still
      # applies. Revisit only if Jolt gains an RTTI build option we want.
      list(APPEND _assisi_san_extra -fno-sanitize=vptr)
    endif()
    target_compile_options(Assisi-Sanitize INTERFACE
      -fsanitize=${_assisi_san_list}
      ${_assisi_san_extra}
      -fno-omit-frame-pointer
      -g
    )
    target_link_options(Assisi-Sanitize INTERFACE
      -fsanitize=${_assisi_san_list}
      ${_assisi_san_extra}
    )
  endif()
endif()

# ------------------------------------------------------------
# Dependencies (FetchContent — no Conan required)
# ------------------------------------------------------------
include(FetchContent)

# Keep the dependency tree inside this build directory, spelled the way CMake
# spells that directory *now* rather than the way it was spelled the day the
# cache was created.
#
# include(FetchContent) above already seeds FETCHCONTENT_BASE_DIR into the cache,
# so a plain (non-FORCE) set() here can never change it again — whatever path the
# very first configure recorded is permanent. That first spelling is the path
# cmake was invoked with; every later configure resolves the directory's real
# on-disk case instead. On Windows the two disagree whenever the tree was ever
# configured through a differently-cased path ("C:/Dev/assisi" for a directory
# actually named "C:/Dev/Assisi"), and nothing complains, because both spellings
# open the same directory.
#
# Ninja is where it stops being harmless: it compares paths as case-sensitive
# strings, so the two spellings are two unrelated nodes. Any dependency that
# *generates* a source under _deps — GameNetworkingSockets running protoc is the
# one in this tree — then declares the output under one spelling and compiles it
# under the other:
#
#   ninja: error: '.../steamnetworkingsockets_messages_certs.pb.cc', needed by
#   '.../steamnetworkingsockets_messages_certs.pb.cc.obj', missing and no known
#   rule to make it
#
# FORCE keeps the cached value tracking CMAKE_BINARY_DIR, so the two spellings
# cannot drift apart. It also means -DFETCHCONTENT_BASE_DIR= is not honoured;
# deps are per-build-directory by design here, and sharing one base dir between
# presets would make them fight over the <name>-build subdirectories anyway.
set(FETCHCONTENT_BASE_DIR "${CMAKE_BINARY_DIR}/_deps" CACHE PATH "" FORCE)
# Skip remote update checks on subsequent configures (fast reconfigure).
set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "" FORCE)

# Keep third-party dependency configuration quiet. FetchContent pulls in a lot
# of vendored CMake we don't own and can't clean up: glm's pre-3.10
# cmake_minimum_required, assimp's CMP0175 add_custom_command usage, and pages of
# message(STATUS) chatter (importer lists, "compiling zlib", version banners).
# All of it buries our own build output, so we hush it for the duration of the
# FetchContent block and restore normal verbosity afterwards. Two companion
# pieces complete the muffling: -Wno-dev / -Wno-deprecated live in CMakePresets'
# base preset (they silence the CMake author/deprecation warnings that a raised
# log level would still print), and each dependency's include directories are
# marked SYSTEM (the SYSTEM keyword on FetchContent_Declare, or SYSTEM on our
# own include dirs) so their headers don't trip our /W4 + -Wconversion warnings
# when we include them.
set(_assisi_saved_message_log_level "${CMAKE_MESSAGE_LOG_LEVEL}")
set(CMAKE_MESSAGE_LOG_LEVEL NOTICE)   # hide dep message(STATUS); keep WARNING/ERROR

# Silence the CMake author/deprecation warnings that vendored dep CMake emits
# (glm's pre-3.10 cmake_minimum_required; assimp's CMP0175 add_custom_command
# usage). These MUST be set here rather than only via CMakePresets' `warnings`
# field: the preset's -Wno-dev/-Wno-deprecated only apply to an explicit
# `cmake --preset` run, but Ninja's auto-reconfigure ("Re-running CMake" on every
# build) regenerates without them, so the preset alone leaves these showing on
# every incremental build. CMAKE_WARN_DEPRECATED is restored after the block, and
# CMP0175 is set as a per-policy *default* (only affects subdirs that don't set
# it) and unset afterwards, so our own add_custom_command calls (e.g. reflectgen)
# are still held to the current-CMake standard.
# CMAKE_WARN_DEPRECATED is read from the cache, so a plain set() is ignored — it
# must be forced in the cache. Save the prior cache state and restore it after the
# block so our own CMake keeps its deprecation diagnostics.
if (DEFINED CACHE{CMAKE_WARN_DEPRECATED})
    set(_assisi_had_warn_deprecated ON)
    set(_assisi_saved_warn_deprecated "$CACHE{CMAKE_WARN_DEPRECATED}")
else()
    set(_assisi_had_warn_deprecated OFF)
endif()
set(CMAKE_WARN_DEPRECATED OFF CACHE BOOL "" FORCE)
set(CMAKE_POLICY_DEFAULT_CMP0175 OLD)   # assimp: add_custom_command without PRE/POST_BUILD

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

# --- GLFW
set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glfw3
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.5.1
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(glfw3)
# glfw3.h includes <GL/gl.h> unless told not to. We are a Vulkan renderer and
# never touch GL, but the include still has to resolve, so a machine without
# the GL development headers installed fails to compile — a dependency on
# something we don't use. Set on the target rather than per-file: it was
# per-file before, three of the five includers forgot it, and which ones
# forgot is invisible until you build on such a machine.
target_compile_definitions(glfw INTERFACE GLFW_INCLUDE_NONE)

# glfw-desktop-title-bars.patch: on Wayland, GLFW leaves title bars to libdecor
# wherever that is installed. The one in Steam's container draws a plain bar of
# its own for a window that hid its title bar and shows it again, even where the
# desktop draws title bars, as KDE does. The patch has GLFW ask such a desktop
# directly. One that draws none, such as GNOME, still gets libdecor's.
#
# Applied as the fastgltf patch below is, and for the same reason.
find_package(Git REQUIRED)
set(_glfw_patch "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/glfw-desktop-title-bars.patch")
execute_process(
    COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${_glfw_patch}"
    WORKING_DIRECTORY "${glfw3_SOURCE_DIR}"
    RESULT_VARIABLE _glfw_patched
    OUTPUT_QUIET ERROR_QUIET
)
if (NOT _glfw_patched EQUAL 0)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply "${_glfw_patch}"
        WORKING_DIRECTORY "${glfw3_SOURCE_DIR}"
        RESULT_VARIABLE _glfw_patch_rc
    )
    if (NOT _glfw_patch_rc EQUAL 0)
        message(FATAL_ERROR "Could not apply ${_glfw_patch} to ${glfw3_SOURCE_DIR}. "
                            "Refresh the patch against the pinned glfw tag.")
    endif()
    message(STATUS "glfw: applied glfw-desktop-title-bars.patch")
endif()

# --- GLM (header-only)
set(GLM_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.1
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(glm)
# Every conversion between vector types is written out: a dvec3 narrowed to a
# vec3 without a word is a position losing its precision unseen. Set on glm's
# own target, so it also reaches a file that includes GLM's headers directly.
target_compile_definitions(glm INTERFACE GLM_FORCE_EXPLICIT_CTOR)

# glm-no-narrowing-assignment.patch: GLM_FORCE_EXPLICIT_CTOR covers
# construction, but an assignment operator cannot be explicit, and GLM's
# cross-type operator= and compound operators (+=, *= and the rest, on vectors
# and quaternions) narrow with a static_cast inside. The patch adds a
# static_assert to each that refuses a wider type than the vector's own, so
# `vec3 = dvec3` fails to build as `vec3 v = dvec3` already does. Widening is
# untouched: `dvec3 += vec3` still compiles.
#
# Applied as the fastgltf patch below is, and for the same reason.
find_package(Git REQUIRED)
set(_glm_patch "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/glm-no-narrowing-assignment.patch")
execute_process(
    COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${_glm_patch}"
    WORKING_DIRECTORY "${glm_SOURCE_DIR}"
    RESULT_VARIABLE _glm_patched
    OUTPUT_QUIET ERROR_QUIET
)
if (NOT _glm_patched EQUAL 0)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply "${_glm_patch}"
        WORKING_DIRECTORY "${glm_SOURCE_DIR}"
        RESULT_VARIABLE _glm_patch_rc
    )
    if (NOT _glm_patch_rc EQUAL 0)
        message(FATAL_ERROR "Could not apply ${_glm_patch} to ${glm_SOURCE_DIR}. "
                            "Refresh the patch against the pinned glm tag.")
    endif()
    message(STATUS "glm: applied glm-no-narrowing-assignment.patch")
endif()

# --- stb (header-only; no CMake build)
# Pinned to a bare commit, so NO GIT_SHALLOW: a depth-1 fetch can only grab a
# ref tip, and once upstream moves past this commit a shallow clone can no longer
# check it out ("reference is not a tree"). A full clone can reach any commit.
# No DOWNLOAD_ONLY: it is not a FetchContent_Declare keyword — it leaks into the
# underlying ExternalProject_Add git-clone args and corrupts them. stb ships no
# root CMakeLists, so MakeAvailable just populates it (no add_subdirectory) anyway.
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        21866938dc8288aec83f31bb02e655a0d3847cd7 # stb has no tagged releases; pinned to a specific commit
)
FetchContent_MakeAvailable(stb)

# stb-progressive-jpeg-last-blocks.patch: stb stops decoding a progressive JPEG's
# scan once it has read the scan's last byte, though the bits it read ahead still
# hold the last blocks. They come out grey in a greyscale file and slightly wrong
# in a colour one. The patch is stb's own fix, which no release has yet.
#
# Applied as the fastgltf patch below is, and for the same reason.
set(_stb_patch "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/stb-progressive-jpeg-last-blocks.patch")
execute_process(
    COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${_stb_patch}"
    WORKING_DIRECTORY "${stb_SOURCE_DIR}"
    RESULT_VARIABLE _stb_patched
    OUTPUT_QUIET ERROR_QUIET
)
if (NOT _stb_patched EQUAL 0)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply "${_stb_patch}"
        WORKING_DIRECTORY "${stb_SOURCE_DIR}"
        RESULT_VARIABLE _stb_patch_rc
    )
    if (NOT _stb_patch_rc EQUAL 0)
        message(FATAL_ERROR "Could not apply ${_stb_patch} to ${stb_SOURCE_DIR}. "
                            "Refresh the patch against the pinned stb commit.")
    endif()
    message(STATUS "stb: applied stb-progressive-jpeg-last-blocks.patch")
endif()
add_library(stb-headers INTERFACE)
target_include_directories(stb-headers SYSTEM INTERFACE "${stb_SOURCE_DIR}")
add_library(stb::stb ALIAS stb-headers)

# --- stb_image_resize2 (image resizing, used for mips)
# A repository of its own: the copy left in stb's deprecated/ gets no fixes.
# Pinned to a commit and so cloned in full, as stb is.
FetchContent_Declare(stb_image_resize
    GIT_REPOSITORY https://github.com/nothings/stb_image_resize.git
    GIT_TAG        72be8edf031995a812fb4779a64abd2421190c2c # 2.53; it has no tagged releases
)
FetchContent_MakeAvailable(stb_image_resize)
add_library(stb-image-resize-headers INTERFACE)
target_include_directories(stb-image-resize-headers SYSTEM INTERFACE "${stb_image_resize_SOURCE_DIR}")
add_library(stb::image_resize ALIAS stb-image-resize-headers)

# --- libwebp (WebP decode, incl. animated frames via the demux/AnimDecoder API)
# stb_image can't read WebP, so movies and the editor's loading spinner are
# decoded here instead. We only need to *decode*, so disable every encoder/tool/mux and
# the JS/extras targets — libwebp still builds the `webp` + `webpdemux` static
# libs that WebPAnimDecoder lives in. Marked SYSTEM so its headers don't trip our
# strict warnings. libwebp ships a proper root CMakeLists, so MakeAvailable
# add_subdirectory()s it and the targets below become linkable.
set(WEBP_BUILD_ANIM_UTILS OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_CWEBP      OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_DWEBP      OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_GIF2WEBP   OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_IMG2WEBP   OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_VWEBP      OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBPINFO   OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBPMUX    OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_EXTRAS     OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_WEBP_JS    OFF CACHE BOOL "" FORCE)
set(WEBP_BUILD_FUZZTEST   OFF CACHE BOOL "" FORCE)
FetchContent_Declare(libwebp
    GIT_REPOSITORY https://github.com/webmproject/libwebp.git
    GIT_TAG        v1.6.0
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(libwebp)

# --- bc7enc (BC7 block encoder + decoder, used by Assisi::Image)
#
# stb_dxt.h (already in the stb checkout) covers BC1, BC3, BC4 and BC5; BC7 is the
# one colour format it has no encoder for, and it is the one base-colour maps need.
#
# SOURCE_SUBDIR names a directory that does not exist, so MakeAvailable populates
# the source without add_subdirectory'ing it. The upstream CMakeLists builds a
# command-line tool against OpenMP rather than a library, and adding it would drag
# both into every configure. The two files below are the whole encoder/decoder and
# depend on nothing else in that repository.
#
# The repository publishes no tags, so the pin is a commit.
FetchContent_Declare(bc7enc
    GIT_REPOSITORY https://github.com/richgel999/bc7enc_rdo.git
    GIT_TAG        b9438627eef73a1157e84201b6fa6eb2ffd6d9f0 # bc7enc_rdo has no tagged releases; pinned to a specific commit
    SOURCE_SUBDIR  cmake-entry-point-that-does-not-exist
)
FetchContent_MakeAvailable(bc7enc)

# bc7enc.cpp is the BC7 encoder and bc7decomp.cpp its decoder. rgbcx.cpp carries
# the BC1-BC5 unpackers, which is how a BC4 or BC5 block is read back — stb_dxt
# encodes those two but cannot decode them.
add_library(bc7enc STATIC
    "${bc7enc_SOURCE_DIR}/bc7enc.cpp"
    "${bc7enc_SOURCE_DIR}/bc7decomp.cpp"
    "${bc7enc_SOURCE_DIR}/rgbcx.cpp"
)
target_include_directories(bc7enc SYSTEM PUBLIC "${bc7enc_SOURCE_DIR}")
# Deliberately not Assisi_apply_defaults: this is vendored third-party source and
# does not compile clean under our warning set. Ours stay on everywhere else.
set_target_properties(bc7enc PROPERTIES POSITION_INDEPENDENT_CODE ON)
if (MSVC)
    target_compile_options(bc7enc PRIVATE /w)
else()
    target_compile_options(bc7enc PRIVATE -w)
endif()
add_library(bc7enc::bc7enc ALIAS bc7enc)

# --- lz4 (pak slice compression, the fast-to-decompress codec)
#
# Built by hand from its two sources for the reason bc7enc is: upstream's CMake
# lives under build/cmake and builds command-line tools this build never runs.
# lz4hc.c is the high-compression encoder; the decoder is in lz4.c.
FetchContent_Declare(lz4
    GIT_REPOSITORY https://github.com/lz4/lz4.git
    GIT_TAG        v1.12.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  cmake-entry-point-that-does-not-exist
)
FetchContent_MakeAvailable(lz4)
add_library(lz4_static STATIC
    "${lz4_SOURCE_DIR}/lib/lz4.c"
    "${lz4_SOURCE_DIR}/lib/lz4hc.c"
)
target_include_directories(lz4_static SYSTEM PUBLIC "${lz4_SOURCE_DIR}/lib")
set_target_properties(lz4_static PROPERTIES POSITION_INDEPENDENT_CODE ON)
if (MSVC)
    target_compile_options(lz4_static PRIVATE /w)
else()
    target_compile_options(lz4_static PRIVATE -w)
endif()
add_library(lz4::lz4 ALIAS lz4_static)

# --- zstd (pak slice compression, the smaller-output codec)
#
# Through upstream's own CMake, which is the supported way to build it: the
# sources span several directories and an assembly decoder whose inclusion
# depends on the platform. Everything but the static library is switched off.
set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_SHARED   OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_STATIC   ON  CACHE BOOL "" FORCE)
set(ZSTD_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_CONTRIB  OFF CACHE BOOL "" FORCE)
set(ZSTD_LEGACY_SUPPORT OFF CACHE BOOL "" FORCE)
set(ZSTD_MULTITHREAD_SUPPORT OFF CACHE BOOL "" FORCE)
FetchContent_Declare(zstd
    GIT_REPOSITORY https://github.com/facebook/zstd.git
    GIT_TAG        v1.6.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  build/cmake
    SYSTEM
)
FetchContent_MakeAvailable(zstd)
add_library(zstd::zstd ALIAS libzstd_static)

# --- miniaudio (audio device output, capture and decoding; Assisi::Audio)
#
# Built from upstream's miniaudio.c rather than a header compiled in one of ours,
# so the move to a separate .c/.h pair upstream is a tag bump. Its own CMake
# builds examples and tests this build never runs.
#
# The engine layer and resource manager are compiled out: they start loading
# threads of their own, and loading here goes through the job system. The
# defines are PUBLIC because they change struct layouts, so every file that
# includes the header must see the ones the library was built with.
#
# Linux backends (ALSA, PulseAudio, JACK) are opened with dlopen at run time,
# which keeps them out of the game's needed libraries. MA_NO_RUNTIME_LINKING
# would link them directly and must stay undefined.
FetchContent_Declare(miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG        0.11.26
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  cmake-entry-point-that-does-not-exist
)
FetchContent_MakeAvailable(miniaudio)

# Two fixes for losing a device mid-game, both reached on PulseAudio:
#
# miniaudio-pulse-device-info-error.patch: PulseAudio answers a failed device
# lookup, such as a sink unplugged a moment ago, with a null info and a negative
# end-of-list. miniaudio's lookup callbacks only stop on a positive one and
# dereference the null, so opening a device as it disappears crashes.
#
# miniaudio-uninit-wakes-data-loop.patch: ma_device_uninit waits for the worker
# thread without waking the PulseAudio loop it is blocked in, as ma_device_stop
# does. A stream whose device has gone never wakes it, so closing a lost device
# hangs forever.
#
# Applied the way the NVRHI patches are, for the reason given there: the shared
# source cache skips a FetchContent patch step. Each touches a different part of
# the file, so they apply in either order.
find_package(Git REQUIRED)
foreach(_miniaudio_patch_name miniaudio-pulse-device-info-error.patch miniaudio-uninit-wakes-data-loop.patch)
    set(_miniaudio_patch "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/${_miniaudio_patch_name}")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${_miniaudio_patch}"
        WORKING_DIRECTORY "${miniaudio_SOURCE_DIR}"
        RESULT_VARIABLE _miniaudio_patched
        OUTPUT_QUIET ERROR_QUIET
    )
    if (NOT _miniaudio_patched EQUAL 0)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" apply "${_miniaudio_patch}"
            WORKING_DIRECTORY "${miniaudio_SOURCE_DIR}"
            RESULT_VARIABLE _miniaudio_patch_rc
        )
        if (NOT _miniaudio_patch_rc EQUAL 0)
            message(FATAL_ERROR "Could not apply ${_miniaudio_patch} to ${miniaudio_SOURCE_DIR}. "
                                "Refresh the patch against the pinned miniaudio tag.")
        endif()
        message(STATUS "miniaudio: applied ${_miniaudio_patch_name}")
    endif()
endforeach()

# Our own implementation file rather than upstream's miniaudio.c, so that it can
# compile in the stb_vorbis.c miniaudio ships with, which is its Ogg Vorbis
# decoder. MP3 is compiled out: a game's sounds are WAV, FLAC or Ogg Vorbis, and
# the editor must refuse an MP3 the cook would refuse.
add_library(miniaudio STATIC "${CMAKE_CURRENT_SOURCE_DIR}/cmake/miniaudio/miniaudio.c")
target_include_directories(miniaudio SYSTEM PUBLIC "${miniaudio_SOURCE_DIR}")
target_compile_definitions(miniaudio PUBLIC MA_NO_ENGINE MA_NO_RESOURCE_MANAGER MA_NO_MP3)
set_target_properties(miniaudio PROPERTIES POSITION_INDEPENDENT_CODE ON)
if (MSVC)
    target_compile_options(miniaudio PRIVATE /w)
else()
    target_compile_options(miniaudio PRIVATE -w)
    find_package(Threads REQUIRED)
    target_link_libraries(miniaudio PRIVATE Threads::Threads ${CMAKE_DL_LIBS} m)
endif()
add_library(miniaudio::miniaudio ALIAS miniaudio)

# --- pl_mpeg (MPEG-1 video and MP2 sound decoding; Assisi::Movie)
#
# One header, compiled here as a library of its own because it does not build
# clean under our warning set. Reading files is compiled out, since assets come
# from a package as bytes. That define is PUBLIC because the header declares a
# different set of functions with it.
#
# The repository publishes no tags, so the pin is a commit.
FetchContent_Declare(pl_mpeg
    GIT_REPOSITORY https://github.com/phoboslab/pl_mpeg.git
    GIT_TAG        c871f2be022ece7ef4f64230b4fb8e1fb9eb6023 # pl_mpeg has no tagged releases; pinned to a specific commit
    SOURCE_SUBDIR  cmake-entry-point-that-does-not-exist
)
FetchContent_MakeAvailable(pl_mpeg)
add_library(pl_mpeg STATIC "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pl_mpeg/pl_mpeg.c")
target_include_directories(pl_mpeg SYSTEM PUBLIC "${pl_mpeg_SOURCE_DIR}")
target_compile_definitions(pl_mpeg PUBLIC PLM_NO_STDIO)
set_target_properties(pl_mpeg PROPERTIES POSITION_INDEPENDENT_CODE ON)
if (MSVC)
    target_compile_options(pl_mpeg PRIVATE /w)
else()
    target_compile_options(pl_mpeg PRIVATE -w)
endif()
add_library(pl_mpeg::pl_mpeg ALIAS pl_mpeg)

# --- Assimp (deferred catch-all import backend; off by default, see ASSISI_ENABLE_ASSIMP)
if (ASSISI_ENABLE_ASSIMP)
    # Vendor zlib+minizip rather than picking up a system minizip. On distros that
    # ship minizip (e.g. Arch/Manjaro), assimp finds it via pkg-config but its headers
    # live under /usr/include/minizip/, whereas ZipArchiveIOSystem.cpp does
    # #include <unzip.h> unqualified -> "unzip.h: No such file". Forcing the bundled
    # build sets ASSIMP_BUILD_MINIZIP and adds contrib/unzip to the include path.
    set(ASSIMP_BUILD_ZLIB         ON  CACHE BOOL "" FORCE)
    # Assimp compiles its own sources with -Werror; newer GCC (13+) emits warnings in
    # upstream loaders (e.g. unused-but-set-variable in MS3DLoader.cpp) that we can't
    # fix without patching the vendored tree. Don't fail our build on assimp's warnings.
    set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_TESTS        OFF CACHE BOOL "" FORCE)
    set(ASSIMP_INSTALL            OFF CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_ASSIMP_TOOLS OFF CACHE BOOL "" FORCE)
    set(ASSIMP_NO_EXPORT          ON  CACHE BOOL "" FORCE)
    FetchContent_Declare(assimp
        GIT_REPOSITORY https://github.com/assimp/assimp.git
        GIT_TAG        v5.4.3
        GIT_SHALLOW    TRUE
        SYSTEM
    )
    FetchContent_MakeAvailable(assimp)
    if (NOT TARGET assimp::assimp)
        add_library(assimp::assimp ALIAS assimp)
    endif()
endif()

# --- fastgltf (glTF 2.0 loader; the runtime mesh-import backend in Geometry).
# Depends only on simdjson, which its CMake fetches automatically.
set(FASTGLTF_ENABLE_TESTS    OFF CACHE BOOL "" FORCE)
set(FASTGLTF_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FASTGLTF_ENABLE_DOCS     OFF CACHE BOOL "" FORCE)
FetchContent_Declare(fastgltf
    GIT_REPOSITORY https://github.com/spnda/fastgltf.git
    GIT_TAG        v0.9.0
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(fastgltf)

# fastgltf-unreachable-after-return.patch: AccessorBoundsArray::ForType and both
# data() overloads end with FASTGLTF_UNREACHABLE after an if constexpr chain that
# has already returned. MSVC's C4702 comes from the code generator, which SYSTEM
# headers do not quiet, so under /WX the debug preset fails every file that
# instantiates them. The patch moves each into an else, as upstream has since done
# for data() but not yet ForType.
#
# Applied the way the NVRHI patches are, for the reason given there: the shared
# source cache skips a FetchContent patch step.
find_package(Git REQUIRED)
set(_fastgltf_patch "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/fastgltf-unreachable-after-return.patch")
execute_process(
    COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${_fastgltf_patch}"
    WORKING_DIRECTORY "${fastgltf_SOURCE_DIR}"
    RESULT_VARIABLE _fastgltf_patched
    OUTPUT_QUIET ERROR_QUIET
)
if (NOT _fastgltf_patched EQUAL 0)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply "${_fastgltf_patch}"
        WORKING_DIRECTORY "${fastgltf_SOURCE_DIR}"
        RESULT_VARIABLE _fastgltf_patch_rc
    )
    if (NOT _fastgltf_patch_rc EQUAL 0)
        message(FATAL_ERROR "Could not apply ${_fastgltf_patch} to ${fastgltf_SOURCE_DIR}. "
                            "Refresh the patch against the pinned fastgltf tag.")
    endif()
    message(STATUS "fastgltf: applied fastgltf-unreachable-after-return.patch")
endif()

# --- Jolt Physics
set(FLOATING_POINT_EXCEPTIONS_ENABLED    OFF CACHE BOOL "" FORCE)
set(USE_ASSERTS                          OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY      OFF CACHE BOOL "" FORCE)
set(TARGET_UNIT_TESTS                    OFF CACHE BOOL "" FORCE)
set(TARGET_HELLO_WORLD                OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST           OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES                    OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER                     OFF CACHE BOOL "" FORCE)
# Jolt splits an ObjectLayer between a collision channel and the mask of channels
# it collides with, so the default 16 bits would cap the engine at 8 channels.
# Jolt turns this into a PUBLIC compile definition on its own target, which is
# what keeps ObjectLayer one width here and inside Jolt — the two disagreeing
# would corrupt every layer silently, so PhysicsWorld.cpp also static_asserts it.
set(OBJECT_LAYER_BITS                 32  CACHE STRING "" FORCE)
# Jolt never throws, but with exceptions off it puts _HAS_EXCEPTIONS=0 on its
# PUBLIC interface for MSVC, which reaches every target above Physics and not
# the ones below it. That macro changes the layout of std::exception, so the two
# halves of the program build nlohmann::json's parse_error to two different
# layouts and the linker keeps one: Core's parser then destroys a rejected
# document's error with the other half's destructor and crashes on Windows. On,
# everything is built against one standard library.
set(CPP_EXCEPTIONS_ENABLED            ON  CACHE BOOL "" FORCE)
# Jolt's own debug symbols are /Zi, which ccache refuses, and its CMake is too
# old for CMAKE_MSVC_DEBUG_INFORMATION_FORMAT to reach it. Off here, and given
# /Z7 below like everything else.
set(GENERATE_DEBUG_SYMBOLS            OFF CACHE BOOL "" FORCE)
# Jolt's compute shaders simulate hair, which the engine does not have. On, each
# would look for a graphics SDK and compile shaders with it.
set(JPH_USE_DX12                      OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK                        OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL                       OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE               OFF CACHE BOOL "" FORCE)
# Positions stay exact far from the origin; Jolt keeps everything else in
# floats. Jolt makes it a PUBLIC definition, and every machine in a session must
# match: saved physics state and determinism do not carry between the builds.
# A plain variable, which Jolt's option() defers to, rather than a cache entry:
# a cached ON outlives this file, so a build directory reused for code written
# against float Jolt would keep building doubles and fail to compile.
unset(DOUBLE_PRECISION CACHE)
set(DOUBLE_PRECISION ON)
FetchContent_Declare(JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG        v5.7.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  Build
    SYSTEM
)
FetchContent_MakeAvailable(JoltPhysics)
# Jolt builds itself with /WX, and newer Windows SDKs (10.0.26100+) emit a
# warning in wingdi.h that would fail the build. Downgrade to warning-only for
# Jolt only.
if (MSVC)
    target_compile_options(Jolt PRIVATE /WX- $<$<CONFIG:Debug,RelWithDebInfo>:/Z7>)
endif()
if (NOT TARGET Jolt::Jolt)
    add_library(Jolt::Jolt ALIAS Jolt)
endif()

# --- nlohmann/json
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install    OFF CACHE BOOL "" FORCE)
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.12.0
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(nlohmann_json)

# --- PCRE2 (the regular expressions a Mondrian text field validates against)
# The 8-bit library alone, without its own tools or test suite. A field compiles
# its pattern once and matches a short string against it, so what matters here
# is not throughput but two things this library has and the standard one does
# not: a partial match, which says whether half-typed text could still become
# valid, and a match limit, which bounds a pattern that would otherwise
# backtrack for the rest of the frame. Unicode support is what lets a pattern
# count characters rather than bytes.
set(PCRE2_BUILD_PCRE2_8   ON  CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2_16  OFF CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2_32  OFF CACHE BOOL "" FORCE)
set(PCRE2_SUPPORT_UNICODE ON  CACHE BOOL "" FORCE)
set(PCRE2_BUILD_PCRE2GREP OFF CACHE BOOL "" FORCE)
set(PCRE2_BUILD_TESTS     OFF CACHE BOOL "" FORCE)
set(PCRE2_STATIC_PIC      ON  CACHE BOOL "" FORCE)
FetchContent_Declare(pcre2
    GIT_REPOSITORY https://github.com/PCRE2Project/pcre2.git
    GIT_TAG        pcre2-10.50
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(pcre2)
# PCRE2 names its in-tree targets after their linkage; the namespaced alias
# comes only from its installed config, so provide one here (the same pattern as
# FreeType below).
if (NOT TARGET PCRE2::8BIT)
    if (TARGET pcre2-8-static)
        add_library(PCRE2::8BIT ALIAS pcre2-8-static)
    elseif (TARGET pcre2-8-shared)
        add_library(PCRE2::8BIT ALIAS pcre2-8-shared)
    endif()
endif()

# --- doctest (unit-test framework; header-only, included as SYSTEM headers)
if (ASSISI_BUILD_TESTS)
    # Point SOURCE_SUBDIR at a nonexistent path so MakeAvailable populates the
    # headers but never add_subdirectory()s doctest's own CMakeLists. We only
    # need ${doctest_SOURCE_DIR} for the include path, not its build targets.
    FetchContent_Declare(doctest
        GIT_REPOSITORY https://github.com/doctest/doctest.git
        GIT_TAG        v2.5.3
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  _headers_only_no_build
    )
    FetchContent_MakeAvailable(doctest)
    enable_testing()
endif()

# --- Dear ImGui (docking branch)
# Pinned to a bare docking-branch commit, so NO GIT_SHALLOW: once the docking
# branch advances past this commit a depth-1 fetch stops containing it and the
# checkout fails ("reference is not a tree"). A full clone can reach any commit.
# No DOWNLOAD_ONLY: it is not a FetchContent_Declare keyword — it leaks into the
# underlying ExternalProject_Add git-clone args and corrupts them. ImGui ships no
# root CMakeLists, so MakeAvailable just populates it (no add_subdirectory) anyway.
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        4be08b1ecf7709f15e4274fb2ddac37e121d7d9a # docking-branch commit (no tagged docking release); pinned for reproducibility
)
FetchContent_MakeAvailable(imgui)

# --- FreeType (font rasterizer backing IMGUI_ENABLE_FREETYPE)
# Fetched rather than find_package'd: this project is fully self-contained via
# FetchContent (no vcpkg/Conan), so there is no system FreeType to find on a
# clean Windows tree. Disable every optional external dependency so FreeType
# builds standalone and never picks up a stray system zlib/png or collides with
# assimp's bundled zlib target. FreeType's own CMake defines the
# Freetype::Freetype alias when built as a subproject.
set(FT_DISABLE_ZLIB     ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2    ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG      ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI   ON CACHE BOOL "" FORCE)
FetchContent_Declare(freetype
    GIT_REPOSITORY https://github.com/freetype/freetype.git
    GIT_TAG        VER-2-15-0
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(freetype)
# FreeType's in-tree build defines the target "freetype"; the namespaced
# Freetype::Freetype alias only comes from its installed find_package config.
# Provide the alias ourselves so downstream links are backend-agnostic (same
# pattern as assimp above).
if (NOT TARGET Freetype::Freetype)
    add_library(Freetype::Freetype ALIAS freetype)
endif()

add_library(Assisi-ImGui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/imgui_demo.cpp"
    # FreeType font rasterizer: proper hinting/anti-aliasing, so UI text is crisp
    # rather than the soft look stb_truetype gives (especially at editor sizes).
    "${imgui_SOURCE_DIR}/misc/freetype/imgui_freetype.cpp"
)
target_include_directories(Assisi-ImGui SYSTEM PUBLIC "${imgui_SOURCE_DIR}")
# IMGUI_ENABLE_FREETYPE makes ImGui build its font atlas through FreeType by
# default (PUBLIC so any TU that includes imgui.h sees the FreeType-gated APIs).
# Freetype::Freetype comes from the FetchContent block above, not find_package.
target_compile_definitions(Assisi-ImGui PUBLIC IMGUI_ENABLE_FREETYPE)
target_link_libraries(Assisi-ImGui PUBLIC Freetype::Freetype)
# ImGui doesn't use our strict warning flags, so don't apply Assisi defaults
add_library(imgui::imgui ALIAS Assisi-ImGui)

set(ASSISI_IMGUI_ROOT "${imgui_SOURCE_DIR}")

# --- ImPlot (plotting widgets built on Dear ImGui)
# Ships no CMake of its own (a source drop like ImGui), so compile it into our
# own static lib against imgui::imgui. Tracks master rather than the v0.16 tag
# because that release predates — and won't build against — ImGui 1.92. No
# post-1.92 release is tagged yet, so pin to a specific master commit.
FetchContent_Declare(implot
    GIT_REPOSITORY https://github.com/epezent/implot.git
    GIT_TAG        d65a2bef53d32502407de3a4be80f191e2f412d7
    # Bare commit pin, so NO GIT_SHALLOW: a depth-1 fetch only grabs the branch
    # tip and can't reach an arbitrary older commit (see the ImGui note above).
    # No DOWNLOAD_ONLY: it is not a FetchContent_Declare keyword — it leaks into
    # the underlying ExternalProject_Add git-clone args and corrupts them, which
    # silently skips the clone (see the stb/ImGui notes above). ImPlot ships no
    # root CMakeLists, so MakeAvailable just populates it (no add_subdirectory).
)
FetchContent_MakeAvailable(implot)

add_library(Assisi-ImPlot STATIC
    "${implot_SOURCE_DIR}/implot.cpp"
    "${implot_SOURCE_DIR}/implot_items.cpp"
)
target_include_directories(Assisi-ImPlot SYSTEM PUBLIC "${implot_SOURCE_DIR}")
target_link_libraries(Assisi-ImPlot PUBLIC imgui::imgui)
# Like ImGui, ImPlot isn't written against our strict warning flags — leave defaults off.
add_library(implot::implot ALIAS Assisi-ImPlot)

# --- ImGuizmo (transform manipulator gizmo built on Dear ImGui)
# Unlike ImGui/ImPlot, ImGuizmo ships its own CMakeLists — which builds a duplicate
# imgui target and its example app. We only want the source, so stop MakeAvailable
# from add_subdirectory'ing it by pointing SOURCE_SUBDIR at a directory that holds no
# CMakeLists (the documented populate-only trick — DOWNLOAD_ONLY is not a real
# FetchContent keyword). Then compile the one source we need into our own static lib
# against imgui::imgui (ImGuizmo.cpp needs imgui_internal.h). No release is tagged
# compatible with ImGui 1.92, so pin a specific master commit.
FetchContent_Declare(imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
    GIT_TAG        fd138a7ce089cfcbfee16da8e8692f37a0e9481e
    # Bare commit pin, so NO GIT_SHALLOW: a depth-1 fetch only grabs the branch
    # tip and can't reach this older commit (see the ImGui note above).
    SOURCE_SUBDIR  do-not-configure-imguizmo
)
FetchContent_MakeAvailable(imguizmo)

add_library(Assisi-ImGuizmo STATIC
    "${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp"
)
target_include_directories(Assisi-ImGuizmo SYSTEM PUBLIC "${imguizmo_SOURCE_DIR}/src")
target_link_libraries(Assisi-ImGuizmo PUBLIC imgui::imgui)
# Third-party, not written against our strict warning flags — leave defaults off.
add_library(imguizmo::imguizmo ALIAS Assisi-ImGuizmo)

# --- NVRHI (Vulkan backend only; DX11/DX12 disabled — Windows+Linux via Vulkan)
# Pinned to a bare commit, so NO GIT_SHALLOW: a depth-1 fetch can only grab a
# ref tip, and upstream has moved past this commit, so a shallow clone can no
# longer check it out ("unable to read tree"). A full clone reaches any commit.
set(NVRHI_WITH_VULKAN     ON  CACHE BOOL "" FORCE)
set(NVRHI_WITH_DX11       OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_DX12       OFF CACHE BOOL "" FORCE)
set(NVRHI_WITH_VALIDATION ON  CACHE BOOL "" FORCE)
set(NVRHI_INSTALL         OFF CACHE BOOL "" FORCE)
FetchContent_Declare(nvrhi
    GIT_REPOSITORY https://github.com/NVIDIA-RTX/NVRHI.git
    GIT_TAG        8e8c36e37558acec333204619b95d9d2fcdc4a79 # NVRHI has no tagged releases; pinned to a specific commit
    SYSTEM
)
FetchContent_MakeAvailable(nvrhi)

# NVRHI's Vulkan backend never sets depthClampEnable, and the sun's cascades need
# it: they flatten casters above their near plane onto it, which done per vertex
# bends every long triangle crossing that plane, and lets the far plane cut a
# chunk off the bottom of a tall caster. The patch adds RasterState::
# depthClampEnable, off by default, so no other pipeline changes.
#
# NVRHI's Vulkan backend also returns nullptr from a failed pipeline or pipeline
# layout creation without saying what the driver answered, so a pipeline that
# works everywhere but one GPU leaves a player's log with nothing to go on.
# nvrhi-report-pipeline-failures.patch passes the VkResult to the device's error
# callback, which VulkanContext routes into the log.
#
# NVRHI's bindless tables are partially bound but not update-after-bind, so the
# material table's whole capacity counts against the ordinary per-stage limit on
# sampled images. Intel sets that at 200, and the mesh pipelines would not build.
# nvrhi-bindless-update-after-bind.patch makes immutable bindless tables
# update-after-bind, which counts them against limits in the millions instead.
#
# Applied here rather than as a FetchContent PATCH_COMMAND because the shared
# source cache (cmake/AssisiConfigureCached.cmake) skips the patch step, and a
# cache cloned before a patch existed would otherwise never receive it. The
# reverse check makes each a no-op on a source that already has it; a pin bump
# a patch no longer fits stops the configure rather than building without it.
# Applied in order: each is made against the source with the ones before it.
find_package(Git REQUIRED)
foreach(_nvrhi_patch_name nvrhi-depth-clamp.patch nvrhi-report-pipeline-failures.patch
                          nvrhi-bindless-update-after-bind.patch)
    set(_nvrhi_patch "${CMAKE_CURRENT_SOURCE_DIR}/cmake/patches/${_nvrhi_patch_name}")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${_nvrhi_patch}"
        WORKING_DIRECTORY "${nvrhi_SOURCE_DIR}"
        RESULT_VARIABLE _nvrhi_patched
        OUTPUT_QUIET ERROR_QUIET
    )
    if (NOT _nvrhi_patched EQUAL 0)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" apply "${_nvrhi_patch}"
            WORKING_DIRECTORY "${nvrhi_SOURCE_DIR}"
            RESULT_VARIABLE _nvrhi_patch_rc
        )
        if (NOT _nvrhi_patch_rc EQUAL 0)
            message(FATAL_ERROR "Could not apply ${_nvrhi_patch} to ${nvrhi_SOURCE_DIR}. "
                                "Refresh the patch against the pinned NVRHI commit.")
        endif()
        message(STATUS "NVRHI: applied ${_nvrhi_patch_name}")
    endif()
endforeach()

# --- glslang (GLSL -> SPIR-V compiler, used as a build-time tool only)
set(ENABLE_OPT              OFF CACHE BOOL "" FORCE) # avoids needing SPIRV-Tools-opt / update_glslang_sources.py
set(ENABLE_HLSL             OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES ON  CACHE BOOL "" FORCE) # builds the glslang-standalone compiler executable
set(GLSLANG_TESTS           OFF CACHE BOOL "" FORCE)
set(GLSLANG_ENABLE_INSTALL  OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glslang
    GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git
    GIT_TAG        vulkan-sdk-1.4.350.1
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(glslang)

# glslang's own sources emit array-bounds and maybe-uninitialized warnings under
# GCC at -O2/-O3 (they do not appear in Debug). They are upstream's code, not
# ours, and nothing here can act on them — so silence the dependency's targets
# rather than let a ship build report a dozen warnings that no one will ever fix.
# Only the targets glslang actually defines; guarded so a version bump that drops
# one does not fail the configure.
foreach(_glslang_target
        glslang SPIRV MachineIndependent GenericCodeGen OSDependent
        glslang-default-resource-limits glslang-standalone)
    if (TARGET "${_glslang_target}")
        target_compile_options("${_glslang_target}" PRIVATE
            "$<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>")
    endif()
endforeach()

# --- GameNetworkingSockets (+ protobuf, + abseil) — the networking transport.
#
# This is the one dependency in the tree with a dependency of its own that we
# also have to configure, so it is the longest block here. Read top to bottom:
# protobuf first (GNS find_package()s it), then the generator shim, then GNS.

# ---- protobuf (GNS's wire format for its own handshake/control messages)
#
# Pinned to the current release line rather than the last pre-abseil release
# (21.12, Dec 2022). 21.x is years out of support — no security backports for
# a parser that eats network bytes — and old protobuf fights modern GCC/MSVC.
# The cost is abseil: protobuf's own cmake/abseil-cpp.cmake FetchContent's it
# (pinned by protobuf's cmake/dependencies.cmake) when no system absl is
# found, which is what we want — one fewer version pair for us to keep in
# lockstep.
#
# OVERRIDE_FIND_PACKAGE is the load-bearing keyword: GNS's src/CMakeLists.txt
# calls find_package(Protobuf CONFIG), which would otherwise resolve to the
# *system* protobuf (or fail on a clean machine) instead of the tree we just
# built. With the override, that find_package() is redirected here.
set(protobuf_BUILD_TESTS          OFF CACHE BOOL "" FORCE)
set(protobuf_BUILD_EXAMPLES       OFF CACHE BOOL "" FORCE)
set(protobuf_BUILD_CONFORMANCE    OFF CACHE BOOL "" FORCE)
set(protobuf_WITH_ZLIB            OFF CACHE BOOL "" FORCE)
# Keep protobuf on the *dynamic* CRT, like the rest of this tree.
#
# protobuf defaults this to ON whenever it is built static (which it is here),
# and a static-CRT protobuf is not a private detail: protobuf's CMakeLists
# pushes CMAKE_MSVC_RUNTIME_LIBRARY to MultiThreaded[Debug] for its own
# targets, forwards the same choice to abseil, and GNS then matches whatever
# it sees. Everything else we build uses the default /MD, and MSVC will not
# link the two together:
#
#   libcpmt.lib(...) : error LNK2038: mismatch detected for 'RuntimeLibrary':
#   value 'MT_StaticRelease' doesn't match value 'MD_DynamicRelease'
#   ... : fatal error LNK1319: 150 mismatches detected
#
# Mixing CRTs is not something to paper over with /NODEFAULTLIB either — two
# heaps and two copies of the locale/iostream state in one image is a genuine
# crash, not a linker technicality. OFF is the setting that matches the tree.
set(protobuf_MSVC_STATIC_RUNTIME  OFF CACHE BOOL "" FORCE)
# protoc is a build-time tool: GNS runs it to generate its .pb.cc sources.
# libupb has to stay ON with it: protoc links the libupb target, and with the
# target absent CMake does not error — it degrades the dependency to a plain
# library name and the link fails late with "cannot find -llibupb".
set(protobuf_BUILD_PROTOC_BINARIES ON CACHE BOOL "" FORCE)
set(protobuf_BUILD_LIBUPB          ON CACHE BOOL "" FORCE)
# Fetch abseil rather than link the distro's. protobuf will happily
# find_package(absl CONFIG) and pick up e.g. Arch's shared abseil, which
# silently couples our build to whatever version that machine ships and
# gives the final binary a runtime dependency on it. This tree is
# self-contained by design; make protobuf's dependency resolution match.
set(protobuf_FORCE_FETCH_DEPENDENCIES ON CACHE BOOL "" FORCE)
# protobuf_INSTALL / ABSL_ENABLE_INSTALL are ON *against* our instincts: we
# never run `cmake --install`, and this tree installs nothing. But GNS's own
# CMakeLists unconditionally does install(TARGETS ... EXPORT ...) on its
# static lib, and CMake refuses to generate an export set whose members link
# a target ("libprotobuf") that is in no export set. There is no GNS option
# to suppress its install rules, so the fix is to let protobuf (and, through
# it, abseil) be exportable too. The cost is install rules nobody invokes.
# ...and the same for the two dependencies protobuf itself exports through.
# utf8_range in particular derives its own install flag from protobuf_INSTALL
# with a non-FORCE cache set, so a build directory configured once with
# installs off keeps the stale OFF forever — force all three here.
set(protobuf_INSTALL          ON  CACHE BOOL "" FORCE)
set(ABSL_ENABLE_INSTALL       ON  CACHE BOOL "" FORCE)
set(utf8_range_ENABLE_INSTALL ON  CACHE BOOL "" FORCE)
set(utf8_range_ENABLE_TESTS   OFF CACHE BOOL "" FORCE)
# abseil: no tests, and it must inherit our C++ standard rather than pinning
# its own (a mismatch is an ODR/ABI trap, not a warning).
set(ABSL_PROPAGATE_CXX_STD ON  CACHE BOOL "" FORCE)
set(ABSL_BUILD_TESTING     OFF CACHE BOOL "" FORCE)
FetchContent_Declare(protobuf
    GIT_REPOSITORY https://github.com/protocolbuffers/protobuf.git
    GIT_TAG        v37.1
    GIT_SHALLOW    TRUE
    SYSTEM
    OVERRIDE_FIND_PACKAGE
)
FetchContent_MakeAvailable(protobuf)

# protobuf deprecates its own FieldOptions::weak() and ParseInfoTree
# accessors and then keeps calling them from ~30 places in its own sources,
# so building it emits ~30 -Wdeprecated-declarations. SYSTEM only demotes
# diagnostics attributed to protobuf's *headers* when we include them; these
# come from compiling protobuf's own .cc files, which SYSTEM does not touch.
# Nothing here is actionable short of patching a vendored tree — the same
# situation as assimp's -Werror above — and the noise buries first-party
# warnings, which is the whole point of the warning flags.
foreach(_pb_target IN ITEMS libprotobuf libprotobuf-lite libprotoc protoc)
    if (TARGET "${_pb_target}")
        if (MSVC)
            target_compile_options("${_pb_target}" PRIVATE /wd4996)
        else()
            target_compile_options("${_pb_target}" PRIVATE
                -Wno-deprecated-declarations
                -Wno-deprecated
            )
        endif()
    endif()
endforeach()

# protobuf_generate_cpp() lives in protobuf's *installed* config package
# (cmake/protobuf-module.cmake.in), which a FetchContent/add_subdirectory
# consumer never gets — the source tree only defines the modern
# protobuf_generate(). GNS calls the legacy spelling, so provide it: include
# the generator that does exist, then a thin forwarding shim. This is exactly
# what protobuf's own module-compat shim does, minus the imported-target
# plumbing that is meaningless for an in-tree build.
if (NOT COMMAND protobuf_generate)
    include("${protobuf_SOURCE_DIR}/cmake/protobuf-generate.cmake")
endif()
if (NOT COMMAND protobuf_generate_cpp)
    # protobuf's shim defaults this to TRUE: pass -I for each .proto's own
    # directory, which is what GNS's relative proto paths assume.
    if (NOT DEFINED PROTOBUF_GENERATE_CPP_APPEND_PATH)
        set(PROTOBUF_GENERATE_CPP_APPEND_PATH TRUE)
    endif()
    function(protobuf_generate_cpp SRCS HDRS)
        cmake_parse_arguments(_pgc "" "EXPORT_MACRO" "" ${ARGN})
        if (NOT _pgc_UNPARSED_ARGUMENTS)
            message(SEND_ERROR "protobuf_generate_cpp() called without any .proto files")
            return()
        endif()
        if (PROTOBUF_GENERATE_CPP_APPEND_PATH)
            set(_append_arg APPEND_PATH)
        endif()
        set(_outvar)
        protobuf_generate(${_append_arg} LANGUAGE cpp
            EXPORT_MACRO ${_pgc_EXPORT_MACRO} OUT_VAR _outvar
            PROTOS ${_pgc_UNPARSED_ARGUMENTS})
        set(${SRCS})
        set(${HDRS})
        foreach(_file ${_outvar})
            if (_file MATCHES "cc$")
                list(APPEND ${SRCS} ${_file})
            else()
                list(APPEND ${HDRS} ${_file})
            endif()
        endforeach()
        set(${SRCS} ${${SRCS}} PARENT_SCOPE)
        set(${HDRS} ${${HDRS}} PARENT_SCOPE)
    endfunction()
endif()

# ---- GameNetworkingSockets itself
#
# Pinned to a `master` commit, NOT the newest tag: a v1.6.1 server tells a client
# whose connection it no longer has that it is gone in a form the client ignores,
# so the client waits out its timeout. Record the SHA + date on any bump.
#
# Crypto backend is per-platform:
#   Windows — AES via the OS (BCrypt), 25519 via GNS's bundled reference impl.
#   Linux   — libsodium, built statically below. The system OpenSSL it
#             replaces made every shipped game need libcrypto (and zlib
#             through it) installed, in a version that differs by distro.
# ENABLE_ICE stays at its default ON: the native ICE client is in-tree and
# pulls in nothing extra (USE_STEAMWEBRTC, which *would* drag in Google's
# WebRTC, stays off), so the Stage-7 NAT-traversal path costs a rebuild of
# nothing when we get to it.
set(BUILD_STATIC_LIB         ON  CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIB         OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES           OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS              OFF CACHE BOOL "" FORCE)
set(BUILD_TOOLS              OFF CACHE BOOL "" FORCE)
set(USE_STEAMWEBRTC          OFF CACHE BOOL "" FORCE)
set(Protobuf_USE_STATIC_LIBS ON  CACHE BOOL "" FORCE)
if (WIN32)
    set(USE_CRYPTO      "BCrypt"    CACHE STRING "" FORCE)
    set(USE_CRYPTO25519 "Reference" CACHE STRING "" FORCE)
else()
    # ---- libsodium
    #
    # Built here from its own sources rather than through its autotools build
    # or a third-party CMake wrapper. The wrappers define none of libsodium's
    # HAVE_* feature macros on GCC, which compiles its AES-GCM out entirely and
    # makes crypto_aead_aes256gcm_is_available() return 0 — and GNS refuses to
    # open a connection without it. The macros below are the ones libsodium's
    # own build.zig sets for x86-64 Linux, and the assembly is built with the C
    # as it does there. It cannot be left out: on GCC, the AVX check that
    # AES-GCM depends on is inline assembly enabled by the same HAVE_AVX_ASM
    # that the assembly Curve25519 needs.
    #
    # OVERRIDE_FIND_PACKAGE is what GNS's find_package(sodium) resolves to, so
    # its own Find module, which looks for a system libsodium, never runs.
    FetchContent_Declare(sodium
        GIT_REPOSITORY https://github.com/jedisct1/libsodium.git
        GIT_TAG        1.0.22-RELEASE
        GIT_SHALLOW    TRUE
        SOURCE_SUBDIR  cmake-entry-point-that-does-not-exist
        SYSTEM
        OVERRIDE_FIND_PACKAGE
    )
    FetchContent_MakeAvailable(sodium)

    enable_language(ASM)
    file(GLOB_RECURSE _sodium_sources CONFIGURE_DEPENDS
         "${sodium_SOURCE_DIR}/src/libsodium/*.c"
         "${sodium_SOURCE_DIR}/src/libsodium/*.S")
    add_library(sodium STATIC ${_sodium_sources})

    # version.h is generated by the autotools build. The prebuilt copy the
    # MSVC and Zig builds use goes beside the headers that include it, as the
    # Zig build does: it includes export.h by a path relative to itself.
    configure_file("${sodium_SOURCE_DIR}/builds/msvc/version.h"
                   "${sodium_SOURCE_DIR}/src/libsodium/include/sodium/version.h" COPYONLY)

    target_include_directories(sodium SYSTEM
        PUBLIC
            # Build-tree only, for the export set GNS declares (see below).
            "$<BUILD_INTERFACE:${sodium_SOURCE_DIR}/src/libsodium/include>"
        PRIVATE
            "${sodium_SOURCE_DIR}/src/libsodium/include/sodium"
    )
    target_compile_definitions(sodium
        PUBLIC
            SODIUM_STATIC
        PRIVATE
            _GNU_SOURCE CONFIGURED
            HAVE_ATOMIC_OPS HAVE_C11_MEMORY_FENCES HAVE_GCC_MEMORY_FENCES HAVE_INLINE_ASM
            HAVE_INTTYPES_H HAVE_STDINT_H HAVE_TI_MODE NATIVE_LITTLE_ENDIAN
            TLS=_Thread_local HAVE_CATCHABLE_ABRT HAVE_WEAK_SYMBOLS
            HAVE_CATCHABLE_SEGV HAVE_CLOCK_GETTIME HAVE_GETPID HAVE_MADVISE HAVE_MLOCK
            HAVE_MMAP HAVE_MPROTECT HAVE_NANOSLEEP HAVE_POSIX_MEMALIGN HAVE_PTHREAD
            HAVE_PTHREAD_PRIO_INHERIT HAVE_RAISE HAVE_SYSCONF HAVE_SYS_AUXV_H
            HAVE_SYS_MMAN_H HAVE_SYS_PARAM_H HAVE_SYS_RANDOM_H HAVE_GETAUXVAL
            ASM_HIDE_SYMBOL=.hidden HAVE_AMD64_ASM HAVE_AVX_ASM
            HAVE_CPUID HAVE_MMINTRIN_H HAVE_EMMINTRIN_H HAVE_PMMINTRIN_H HAVE_TMMINTRIN_H
            HAVE_SMMINTRIN_H HAVE_AVXINTRIN_H HAVE_AVX2INTRIN_H HAVE_AVX512FINTRIN_H
            HAVE_WMMINTRIN_H HAVE_RDRAND
    )
    target_compile_options(sodium PRIVATE
        "$<$<COMPILE_LANGUAGE:C>:-fvisibility=hidden;-fno-strict-aliasing;-fno-strict-overflow;-fwrapv;-flax-vector-conversions>"
        -w)
    find_package(Threads REQUIRED)
    target_link_libraries(sodium PUBLIC Threads::Threads)
    set_target_properties(sodium PROPERTIES POSITION_INDEPENDENT_CODE ON)

    set(USE_CRYPTO      "libsodium" CACHE STRING "" FORCE)
    set(USE_CRYPTO25519 "libsodium" CACHE STRING "" FORCE)
endif()
FetchContent_Declare(GameNetworkingSockets
    GIT_REPOSITORY https://github.com/ValveSoftware/GameNetworkingSockets.git
    GIT_TAG        27706bd740db333167f4c6b7f7bf7723479f8aaa # master @ 2026-12-05
    SYSTEM
)
FetchContent_MakeAvailable(GameNetworkingSockets)

# GNS declares an install export set, and CMake refuses to generate one that
# links a target no export set contains. Nothing here is ever installed; this
# only satisfies that check for the libsodium built above.
if (TARGET sodium)
    install(TARGETS sodium EXPORT GameNetworkingSockets ARCHIVE DESTINATION lib)
endif()

# --- Crashpad (Linux only): writes a minidump of a crashed process
#
# Sentry's fork, for its CMake build; Google's own builds only with GN. Linux
# only: Windows writes its minidump itself through DbgHelp (App/CrashReport.cpp),
# which needs nothing beside the game.
#
# The game starts crashpad_handler only when it crashes, and the handler reads
# the dying process from outside and writes the dump, so a corrupt heap in the
# game cannot spoil it. It is built beside the game (apps/game) and ships with it.
#
# Nothing is uploaded, so libcurl is not needed. The fork links its uploader on
# Linux against it; the empty target below stands in for it, and the uploader
# is swapped for Crashpad's own socket one, which needs no library and is what
# its GN build uses. It is never called. zlib is Crashpad's bundled copy, built
# in, so the handler needs no system zlib either.
if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(CRASHPAD_ZLIB_SYSTEM OFF CACHE BOOL "" FORCE)
    add_library(CURL::libcurl INTERFACE IMPORTED)
    FetchContent_Declare(crashpad
        GIT_REPOSITORY https://github.com/getsentry/crashpad.git
        GIT_TAG        b4466c079d6031223049b12f481d9d32c467c235 # master @ 2026-12-04
        EXCLUDE_FROM_ALL
        SYSTEM
    )
    # The handler links its C++ runtime statically, as the game does (apps/game),
    # and for the same reason as there: its C code (zlib) would otherwise put
    # libgcc_s back into its link. Crashpad's directories take the lists as they
    # are when it is added, so they are trimmed around that and put back.
    foreach(_language C ASM)
        set(_crashpad_saved_${_language}_implicit "${CMAKE_${_language}_IMPLICIT_LINK_LIBRARIES}")
        list(REMOVE_ITEM CMAKE_${_language}_IMPLICIT_LINK_LIBRARIES gcc_s gcc_s_asneeded)
    endforeach()
    FetchContent_MakeAvailable(crashpad)
    foreach(_language C ASM)
        set(CMAKE_${_language}_IMPLICIT_LINK_LIBRARIES "${_crashpad_saved_${_language}_implicit}")
    endforeach()

    get_target_property(_crashpad_util_sources crashpad_util SOURCES)
    list(FIND _crashpad_util_sources "net/http_transport_libcurl.cc" _crashpad_curl_uploader)
    if (_crashpad_curl_uploader EQUAL -1)
        message(FATAL_ERROR "Crashpad no longer builds net/http_transport_libcurl.cc into crashpad_util, "
                            "so the libcurl stand-in above no longer fits. Check what the new pin uploads with.")
    endif()
    list(REMOVE_AT _crashpad_util_sources ${_crashpad_curl_uploader})
    list(APPEND _crashpad_util_sources "net/http_transport_socket.cc")
    set_property(TARGET crashpad_util PROPERTY SOURCES "${_crashpad_util_sources}")
endif()

# End of third-party dependencies — restore normal message verbosity and the
# deprecation-warning / policy state so our own configuration output (modules,
# reflectgen, apps) prints and is diagnosed as usual.
set(CMAKE_MESSAGE_LOG_LEVEL "${_assisi_saved_message_log_level}")
if (_assisi_had_warn_deprecated)
    set(CMAKE_WARN_DEPRECATED "${_assisi_saved_warn_deprecated}" CACHE BOOL "" FORCE)
else()
    unset(CMAKE_WARN_DEPRECATED CACHE)
endif()
unset(CMAKE_POLICY_DEFAULT_CMP0175)

# --- Assisi-Deps: aggregate third-party deps into one interface target
add_library(Assisi-Deps INTERFACE)
add_library(Assisi::Deps ALIAS Assisi-Deps)
# Dear ImGui is deliberately absent. It is linked by the modules that actually
# draw with it — Assisi-Debug for the backends, Assisi-Editor for the panels —
# so that a target which does not draw UI cannot acquire it by depending on the
# common bundle. The Game executable is the reason: it must contain no editor,
# and an aggregate that quietly carried ImGui put it in every link in the tree.
target_link_libraries(Assisi-Deps INTERFACE
    glfw
    glm::glm
    stb::stb
)

# ------------------------------------------------------------
# Tooling
# ------------------------------------------------------------
include(cmake/AssisiReflect.cmake)

# ------------------------------------------------------------
# Ship builds: strip at link time.
# Our own code compiles without -g, but several vendored static libs (assimp,
# glslang, SPIRV-Tools, ...) bake -g into their objects regardless of our
# Release build type, dragging ~27 MB of DWARF into the final executable. A
# link-time strip drops all of it no matter which object carried it. Gated on
# Release (ship) only, so RelWithDebInfo (dev) and Debug keep their symbols.
# Placed *after* the FetchContent block so only our modules/apps below inherit
# it — the deps' own tool executables (glslang StandAlone, etc.) are untouched.
if (NOT MSVC)
  add_link_options($<$<CONFIG:Release>:-s>)
endif()

# ------------------------------------------------------------
# Project modules / apps (based on your existing layout)
# ------------------------------------------------------------
# Chiara sits *below* Core and is linked PUBLIC by it. Core's JobSystem is the
# only place worker-thread identity exists, so it has to register those threads
# with the capture — which forces the dependency this way round, not the other.
add_subdirectory(modules/Chiara)
add_subdirectory(modules/Core)
add_subdirectory(modules/Math)
# Image sits just above Core: pixels in, pixels out, with no device anywhere.
# Decode, mip generation and block compression all run on a worker thread or in
# an offline tool, neither of which may link the renderer.
#
# Ahead of Geometry because Geometry names Assisi::Image — a material channel's
# pixel format is a property of what the channel is for, so it belongs beside
# MaterialData rather than in the renderer that happens to upload it.
add_subdirectory(modules/Image)
# Audio needs only Core and Math: it plays samples and decodes files, and knows
# nothing about entities. The layer that turns components into sound sits above ECS.
add_subdirectory(modules/Audio)
# Movie sits on Image and Audio: a movie is pictures and a sound.
add_subdirectory(modules/Movie)
# Steam needs only Core; without the Steamworks SDK it builds a stand-in that
# reports Steam unavailable.
add_subdirectory(modules/Steam)
# Geometry sits above Core+Math+Image and below Render: CPU-side mesh data and
# the mesh-file importer (glTF via fastgltf), with no GPU dependency.
add_subdirectory(modules/Geometry)
add_subdirectory(modules/Window)
add_subdirectory(modules/Render)
# Net sits low, beside Core: a transport with no ECS/Render dependency, so
# anything (asset streaming, telemetry, editor collaboration) may link it later
# without dragging the world in. The replication layer that *does* know about
# entities is a separate module above ECS.
add_subdirectory(modules/Net)
add_subdirectory(modules/ECS)
# NetSync sits above ECS (it replicates entities) and above Net (it sends over
# it), and — like Physics — links neither Render nor Runtime.
add_subdirectory(modules/NetSync)
add_subdirectory(modules/Runtime)
# Cook sits above Runtime because cooking a level means loading it through the
# same SceneSerializer the engine does — a second reader for the format would be
# a second opinion about what a level is.
add_subdirectory(modules/Cook)
add_subdirectory(modules/Physics)
add_subdirectory(modules/Debug)
# Mondrian's core sits on Core alone; its engine layer adds Render. Above both so
# App, which owns the game UI, can link it.
add_subdirectory(modules/Mondrian)
# Sigil, the state-machine language. Its compiler needs nothing but the standard
# library; the cook and editor link it, the game does not.
add_subdirectory(modules/Sigil)
add_subdirectory(modules/App)
add_subdirectory(modules/Editor)

# CMake 4.x scans each binary subdir for CMakePresets.json immediately after
# creating it, before the subdirectory's CMakeLists.txt is processed. Pre-create
# empty stubs so the scan succeeds. Must be done before add_subdirectory.
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/apps/game")
file(WRITE "${CMAKE_BINARY_DIR}/apps/game/CMakePresets.json" "{\"version\":10}")
add_subdirectory(apps/game)
# After apps/game: the cooker links that target's reflection objects, since a
# level may name a component this project declares rather than the engine.
add_subdirectory(apps/cook)
add_subdirectory(apps/pack)
add_subdirectory(apps/sglc)

# Per-module unit tests live in modules/<Name>/tests and are pulled in by each
# module's CMakeLists when ASSISI_BUILD_TESTS is ON (see enable_testing() above).

# reflectgen (the reflection codegen script) has its own Python golden-file tests.
if (ASSISI_BUILD_TESTS)
    add_subdirectory(tools/reflectgen)
    add_subdirectory(tools/assisi)

    # Engine code formats through Core::Format; see the script for why.
    add_test(NAME NoStdFormat
             COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
                     -P "${CMAKE_SOURCE_DIR}/cmake/AssisiNoStdFormat.cmake")
endif()

# Must be last: it counts ACOMP(replicable) types across every header that has
# passed through assisi_reflect(), and that set is only complete once every
# module — tests included — has been added. Test-support components are counted
# too, so a test build's ComponentMask can be wider than a release build's. That
# is correct rather than a bug (those types really do register and really do need
# ordinals) and it is harmless because the width never serializes: masks are
# arrays of component names on disk and on the wire alike.
assisi_generate_replicable_limits()

# Same contract: a requires or excludes may name a component in any module.
assisi_check_component_rules()

# Same contract: an after or before may name a system in any module.
assisi_check_systems_and_events()

# Same contract: a Received<T> may name a message declared in any module.
assisi_generate_message_traits()

# Typed views for the blueprints this project opts in. Here rather than in a
# module for a different reason than the passes above: it attaches to Assisi-App,
# so App must already exist — and the list is a *project* statement about which
# content is allowed to reach into the build graph, which is not a thing a module
# should be deciding on a project's behalf.
#
# The two below are the App test suite's fixtures, and they are the opted-in set
# on purpose: they are what proves the generated field names and the runtime
# member names agree. A game adds its own here.
if (ASSISI_BUILD_TESTS)
    assisi_generate_instance_views(
        ASSET_ROOT "${CMAKE_SOURCE_DIR}/modules/App/tests/blueprints"
        BLUEPRINTS
            "Car=car.abp"
            "ParkingLot=parking_lot.abp"
            "Depot=depot.abp"
    )
endif()

# Notes for module CMakeLists:
# - Each module target should link:
#     Assisi::Options, Assisi::Warnings, Assisi::Perf, Assisi::Deps
#   and optionally Assisi::Sanitize (it is inert unless enabled by preset).

#add_subdirectory(apps/CustomAppName)
