# Moving pictures: GIF, animated WebP and MPEG-1 video, decoded while they play.
# A shipped game links this, unlike the decoders of Assisi-ImageImport, because
# their pictures are far too many to ship decoded.
add_library(Assisi-Movie)
Assisi_apply_defaults(Assisi-Movie)

target_sources(Assisi-Movie
  PUBLIC
    "include/Assisi/Movie/Movie.hpp"
    "include/Assisi/Movie/MoviePlayer.hpp"
    "include/Assisi/Movie/MovieReader.hpp"
    "include/Assisi/Movie/MovieTracks.hpp"
  PRIVATE
    "src/Formats.hpp"
    "src/Gif.cpp"
    "src/Movie.cpp"
    "src/MoviePlayer.cpp"
    "src/Mpeg.cpp"
    "src/WebP.cpp"
)

target_include_directories(Assisi-Movie
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(Assisi-Movie
  PUBLIC
    Assisi::Core
    # Audio: the clip a video's sound becomes.
    Assisi::Audio
    # Image: the DecodedImage every picture is.
    Assisi::Image
  PRIVATE
    # The codecs are this module's own business: what plays a movie asks for
    # pictures and must not inherit their headers.
    stb::stb
    webp
    webpdemux
    pl_mpeg::pl_mpeg
)

# MovieTracks is an AASSET: reflectgen emits its AssetTypeRegistry registration,
# which is what reads a .amov.
assisi_reflect(
  TARGET Assisi-Movie
  HEADERS
    include/Assisi/Movie/MovieTracks.hpp
)

# The "movie" asset kind. The cook step is kept apart so a shipped game, which
# never cooks, does not link it.
assisi_asset_kind(
  TARGET Assisi-Movie
  LOAD   src/MovieKind.cpp
  COOK   src/MovieCook.cpp
)

add_library(Assisi::Movie ALIAS Assisi-Movie)

if (ASSISI_BUILD_TESTS)
  add_subdirectory(tests)
endif()
