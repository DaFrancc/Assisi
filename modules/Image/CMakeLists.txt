add_library(Assisi-Image)
Assisi_apply_defaults(Assisi-Image)

target_sources(Assisi-Image
  PUBLIC
    "include/Assisi/Image/Image.hpp"
    "include/Assisi/Image/Codec.hpp"
    "include/Assisi/Image/CookedTexture.hpp"
  PRIVATE
    "src/Codec.cpp"
    "src/CookedTexture.cpp"
    "src/Image.cpp"
)

target_include_directories(Assisi-Image
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(Assisi-Image
  PUBLIC
    # Core: Errors, Logger and the bit streams a cooked texture reads through.
    Assisi::Core
  PRIVATE
    # The PNG codec behind Codec.hpp, compiled into this library alone.
    stb::stb
)

add_library(Assisi::Image ALIAS Assisi-Image)

# Making an image's smaller copies and block-compressing it: what the editor and
# the cook do to source images, and a game does to the pictures it takes of its
# own models. The codecs are free of any notice a shipped game would have to carry.
add_library(Assisi-ImageProcess)
Assisi_apply_defaults(Assisi-ImageProcess)

target_sources(Assisi-ImageProcess
  PUBLIC
    "include/Assisi/Image/Mips.hpp"
    "include/Assisi/Image/Compress.hpp"
  PRIVATE
    "src/Mips.cpp"
    "src/Compress.cpp"
)

target_link_libraries(Assisi-ImageProcess
  PUBLIC
    Assisi::Image
  PRIVATE
    stb::stb
    stb::image_resize
    bc7enc::bc7enc
)

add_library(Assisi::ImageProcess ALIAS Assisi-ImageProcess)

# Decoding source images in every format an artist may use: what the editor and
# the cook do, and a shipped game never does. A game reads and writes pictures
# through Codec.hpp in Assisi-Image, which knows only PNG. This is a library of
# its own so the game's link cannot reach the rest. Leaving it in Assisi-Image and
# relying on the linker to skip unreferenced objects is not enough: an archive
# member is also pulled in to satisfy a symbol it happens to share with anything
# already linked, and that is decided by link order and optimisation level.
add_library(Assisi-ImageImport)
Assisi_apply_defaults(Assisi-ImageImport)

target_sources(Assisi-ImageImport
  PUBLIC
    "include/Assisi/Image/Decode.hpp"
  PRIVATE
    "src/Decode.cpp"
)

target_link_libraries(Assisi-ImageImport
  PUBLIC
    # Image: the DecodedImage every decode produces, and through it Core, whose
    # AssetSystem every image read goes through.
    Assisi::Image
    # ImageProcess: a decoded image is on its way to being a texture.
    Assisi::ImageProcess
  PRIVATE
    # The codecs are implementation details of this module: a consumer asks for
    # pixels and must not inherit stb's or libwebp's headers to get them.
    stb::stb
    webp
    webpdemux
)

add_library(Assisi::ImageImport ALIAS Assisi-ImageImport)

if (ASSISI_BUILD_TESTS)
  add_subdirectory(tests)
endif()
