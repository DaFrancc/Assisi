add_library(Assisi-Audio)
Assisi_apply_defaults(Assisi-Audio)

target_sources(Assisi-Audio
  PUBLIC
    "include/Assisi/Audio/AudioContext.hpp"
    "include/Assisi/Audio/AudioDevice.hpp"
    "include/Assisi/Audio/AudioDeviceInfo.hpp"
    "include/Assisi/Audio/AudioError.hpp"
    "include/Assisi/Audio/AudioFormat.hpp"
    "include/Assisi/Audio/AudioRenderer.hpp"
    "include/Assisi/Audio/BusConfig.hpp"
    "include/Assisi/Audio/BusLayout.hpp"
    "include/Assisi/Audio/Clip.hpp"
    "include/Assisi/Audio/Mixer.hpp"
    "include/Assisi/Audio/SoundAsset.hpp"
    "include/Assisi/Audio/SoundOutput.hpp"
    "include/Assisi/Audio/Speakers.hpp"
  PRIVATE
    "src/AudioContext.cpp"
    "src/AudioContextImpl.hpp"
    "src/AudioDevice.cpp"
    "src/AudioDeviceTestAccess.hpp"
    "src/AudioError.cpp"
    "src/BusLayout.cpp"
    "src/Clip.cpp"
    "src/Mixer.cpp"
)

target_include_directories(Assisi-Audio
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(Assisi-Audio
  PUBLIC
    # Core: the Logger a device reports a move to another device through.
    Assisi::Core
    # Math: the vectors a sound is placed with.
    Assisi::Math
  PRIVATE
    # Hidden behind pimpls: a consumer plays samples and must not inherit the
    # backend's header to do it.
    miniaudio::miniaudio
)

# BusConfig is an AASSET: reflectgen emits its AssetTypeRegistry registration,
# which is what reads config/buses.json.
assisi_reflect(
  TARGET Assisi-Audio
  HEADERS
    include/Assisi/Audio/BusConfig.hpp
)

# The "sound" asset kind. The cook step is kept apart so a shipped game, which
# never cooks, does not link it.
assisi_asset_kind(
  TARGET Assisi-Audio
  LOAD   src/SoundKind.cpp
  COOK   src/SoundCook.cpp
)

add_library(Assisi::Audio ALIAS Assisi-Audio)

if (ASSISI_BUILD_TESTS)
  add_subdirectory(tests)
endif()
