add_executable(Assisi-Movie-Tests
  main.cpp
  TestGif.cpp
  TestMovieFiles.cpp
  TestMovieKind.cpp
  TestMoviePlayer.cpp
)

# The movie kind and its cook step, taken directly rather than through
# assisi_link_reflections: a static library would drop their registrations.
target_sources(Assisi-Movie-Tests PRIVATE
  $<TARGET_OBJECTS:Assisi-Movie-AssetKind>
  $<TARGET_OBJECTS:Assisi-Movie-AssetCook>
)

Assisi_apply_test_defaults(Assisi-Movie-Tests)

target_include_directories(Assisi-Movie-Tests SYSTEM PRIVATE
  "${doctest_SOURCE_DIR}"
)

target_compile_definitions(Assisi-Movie-Tests PRIVATE
  ASSISI_MOVIE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
  ASSISI_AUDIO_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../Audio/tests/fixtures"
)

target_link_libraries(Assisi-Movie-Tests
  PRIVATE
    Assisi::Movie
)

Assisi_add_doctest_tests(Assisi-Movie-Tests NAME Movie)

set_target_properties(Assisi-Movie-Tests PROPERTIES FOLDER "tests")
