add_library(Assisi-Core)
Assisi_apply_defaults(Assisi-Core)

target_sources(Assisi-Core
  PRIVATE
    "src/Abort.cpp"
    "src/AssetDatabase.cpp"
    "src/AssetDocument.cpp"
    "src/AssetId.cpp"
    "src/AssetIdJson.cpp"
    "src/AssetIgnore.cpp"
    "src/AssetKind.cpp"
    "src/AssetSidecar.cpp"
    "src/AssetStore.cpp"
    "src/AssetSystem.cpp"
    "src/AssetTypeRegistry.cpp"
    "src/Assert.cpp"
    "src/BinaryCodec.cpp"
    "src/BitStream.cpp"
    "src/ConfigReader.cpp"
    "src/ConfigReaderText.cpp"
    "src/ContainerOps.cpp"
    "src/ContentHash.cpp"
    "src/CookedBlob.cpp"
    "src/CookedPayload.cpp"
    "src/CookingProvider.cpp"
    "src/PakCodec.cpp"
    "src/PakFormat.cpp"
    "src/PakProvider.cpp"
    "src/RandomAccessFile.cpp"
    "src/BitmaskJson.cpp"
    "src/ComponentMask.cpp"
    "src/Diagnostics.cpp"
    "src/DisplayedString.cpp"
    "src/EnumLabels.cpp"
    "src/EventCatalog.cpp"
    "src/EventScope.cpp"
    "src/InternedString.cpp"
    "src/StringJson.cpp"
    "src/StringPool.cpp"
    "src/StructRegistry.cpp"
    "src/TaskGroup.cpp"
    "src/FieldMeta.cpp"
    "src/ComponentRegistry.cpp"
    "src/MessageRegistry.cpp"
    "src/JobSystem.cpp"
    "src/JsonRead.cpp"
    "src/LooseFileProvider.cpp"
    "src/Format.cpp"
    "src/Logger.cpp"
    "src/Platform.cpp"
    "src/Sinks.cpp"
  PUBLIC
    "include/Assisi/Core/Assert.hpp"
    "include/Assisi/Core/AssetDatabase.hpp"
    "include/Assisi/Core/AssetId.hpp"
    "include/Assisi/Core/AssetIdJson.hpp"
    "include/Assisi/Core/AssetIgnore.hpp"
    "include/Assisi/Core/AssetKind.hpp"
    "include/Assisi/Core/AssetPath.hpp"
    "include/Assisi/Core/AssetProvider.hpp"
    "include/Assisi/Core/AssetSidecar.hpp"
    "include/Assisi/Core/AssetStore.hpp"
    "include/Assisi/Core/AssetSystem.hpp"
    "include/Assisi/Core/BiMap.hpp"
    "include/Assisi/Core/BitStream.hpp"
    "include/Assisi/Core/ConfigReader.hpp"
    "include/Assisi/Core/ContentHash.hpp"
    "include/Assisi/Core/CookedBlob.hpp"
    "include/Assisi/Core/CursorShape.hpp"
    "include/Assisi/Core/CookedPayload.hpp"
    "include/Assisi/Core/CookingProvider.hpp"
    "include/Assisi/Core/PakCodec.hpp"
    "include/Assisi/Core/PakFormat.hpp"
    "include/Assisi/Core/PakProvider.hpp"
    "include/Assisi/Core/RandomAccessFile.hpp"
    "include/Assisi/Core/ClientId.hpp"
    "include/Assisi/Core/SessionId.hpp"
    "include/Assisi/Core/Diagnostics.hpp"
    "include/Assisi/Core/Errors.hpp"
    "include/Assisi/Core/JobSystem.hpp"
    "include/Assisi/Core/LooseFileProvider.hpp"
    "include/Assisi/Core/EventCatalog.hpp"
    "include/Assisi/Core/EventQueue.hpp"
    "include/Assisi/Core/EventRoute.hpp"
    "include/Assisi/Core/EventScope.hpp"
    "include/Assisi/Core/Format.hpp"
    "include/Assisi/Core/Logger.hpp"
    "include/Assisi/Core/Received.hpp"
    "include/Assisi/Core/Sinks.hpp"
    "include/Assisi/Core/StringHash.hpp"
    "include/Assisi/Core/TaskGroup.hpp"
    "include/Assisi/Core/TrivialString.hpp"
    "include/Assisi/Core/Reflect/Annotations.hpp"
    "include/Assisi/Core/Reflect/AssetDocument.hpp"
    "include/Assisi/Core/Reflect/BinaryCodec.hpp"
    "include/Assisi/Core/Reflect/BitmaskJson.hpp"
    "include/Assisi/Core/Reflect/DecodedMessage.hpp"
    "include/Assisi/Core/Reflect/EnumLabels.hpp"
    "include/Assisi/Core/Reflect/FieldMeta.hpp"
    "include/Assisi/Core/Reflect/ComponentMeta.hpp"
    "include/Assisi/Core/Reflect/MessageInbox.hpp"
    "include/Assisi/Core/Reflect/MessageMeta.hpp"
    "include/Assisi/Core/Reflect/MessageRegistry.hpp"
    "include/Assisi/Core/Reflect/ComponentRegistry.hpp"
    "include/Assisi/Core/Reflect/AssetTypeMeta.hpp"
    "include/Assisi/Core/Reflect/AssetTypeRegistry.hpp"
    "include/Assisi/Core/Reflect/StructMeta.hpp"
    "include/Assisi/Prelude.hpp"
    "include/Assisi/ShortNames.hpp"
)

target_include_directories(Assisi-Core
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

# JobSystem's header holds std::thread, so everything above Core starts threads
# through it. Before glibc 2.34 pthread is a library of its own, and a program
# that does not link it fails with undefined pthread_create.
find_package(Threads REQUIRED)

target_link_libraries(Assisi-Core
  PUBLIC
    Threads::Threads
    nlohmann_json::nlohmann_json
    # Chiara is below Core, not above it: JobSystem registers its workers with
    # the capture. PUBLIC so every module above Core can use the macros without
    # linking it again. Inert (and header-only no-ops) unless built with -c.
    Assisi::Chiara
  PRIVATE
    # The pak codecs. Private: a pak's slices are decompressed inside Core, and
    # nothing above it sees either library's headers.
    lz4::lz4
    zstd::zstd
)

# Math's float checks, which a reflected field's write and the generated compare
# of a predicted component (Reflect/PredictedCompare.hpp, a public header) are
# put through. Below Core rather than above it: Math depends on nothing but glm.
target_link_libraries(Assisi-Core
  PUBLIC
    Assisi::Math
)

add_library(Assisi::Core ALIAS Assisi-Core)

if (ASSISI_BUILD_TESTS)
  add_subdirectory(tests)
endif()