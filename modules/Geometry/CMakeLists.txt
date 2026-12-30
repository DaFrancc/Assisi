add_library(Assisi-Geometry)
Assisi_apply_defaults(Assisi-Geometry)

target_sources(Assisi-Geometry
  PUBLIC
    "include/Assisi/Geometry/CollisionData.hpp"
    "include/Assisi/Geometry/CookedMesh.hpp"
    "include/Assisi/Geometry/MeshData.hpp"
    "include/Assisi/Geometry/Bounds.hpp"
    "include/Assisi/Geometry/MaterialData.hpp"
    "include/Assisi/Geometry/MaterialChannels.hpp"
    "include/Assisi/Geometry/DefaultMeshes.hpp"
    "include/Assisi/Geometry/GroundMask.hpp"
    "include/Assisi/Geometry/GroundRules.hpp"
    "include/Assisi/Geometry/Heightmap.hpp"
    "include/Assisi/Geometry/MeshValidate.hpp"
    "include/Assisi/Geometry/PlacementList.hpp"
    "include/Assisi/Geometry/MaterialFile.hpp"
    "include/Assisi/Geometry/AnimationClip.hpp"
    "include/Assisi/Geometry/AnimationFile.hpp"
    "include/Assisi/Geometry/AnimationSampling.hpp"
    "include/Assisi/Geometry/AnimationBlend.hpp"
    "include/Assisi/Geometry/BlendSpace.hpp"
    "include/Assisi/Geometry/Spline.hpp"
  PRIVATE
    "src/AnimationBlend.cpp"
    "src/AnimationPayload.cpp"
    "src/AnimationPayload.hpp"
    "src/AnimationSampling.cpp"
    "src/BlendSpace.cpp"
    "src/CollisionData.cpp"
    "src/CookedMesh.cpp"
    "src/GroundMask.cpp"
    "src/GroundRules.cpp"
    "src/Heightmap.cpp"
    "src/MeshValidate.cpp"
    "src/PlacementList.cpp"
    "src/Pose.cpp"
    "src/MaterialFile.cpp"
    "src/Spline.cpp"
)

target_include_directories(Assisi-Geometry
  PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(Assisi-Geometry
  PUBLIC
    # Core: Logger and the bit streams a cooked mesh reads through.
    Assisi::Core
    # Math: glm, used by MeshData's vertex layout.
    Assisi::Math
    # Image: PixelFormat and ColorSpace, which MaterialChannels names — a
    # channel's on-GPU format is a property of what the channel is for.
    Assisi::Image
)

add_library(Assisi::Geometry ALIAS Assisi-Geometry)

# Importing glTF and exploding its materials: what the editor and the cook do to
# source meshes, and a shipped game never does. A library of its own so the
# game's link cannot reach fastgltf at all — see Assisi-ImageImport for why
# leaving it to the linker's object selection is not enough.
add_library(Assisi-GeometryImport)
Assisi_apply_defaults(Assisi-GeometryImport)

target_sources(Assisi-GeometryImport
  PUBLIC
    "include/Assisi/Geometry/MeshImporter.hpp"
    "include/Assisi/Geometry/AssetImport.hpp"
    "include/Assisi/Geometry/AnimationImport.hpp"
    "include/Assisi/Geometry/GroundMaskImport.hpp"
    "include/Assisi/Geometry/HeightmapImport.hpp"
    "include/Assisi/Geometry/PlacementListImport.hpp"
    "include/Assisi/Geometry/SmoothingCheck.hpp"
  PRIVATE
    "src/AnimationCooking.cpp"
    "src/AnimationExtract.cpp"
    "src/GltfAnimation.cpp"
    "src/GltfAnimation.hpp"
    "src/GltfSource.cpp"
    "src/GltfSource.hpp"
    "src/GroundMaskImport.cpp"
    "src/HeightmapImport.cpp"
    "src/MeshImporter.cpp"
    "src/AssetImport.cpp"
    "src/PlacementListImport.cpp"
    "src/SmoothingCheck.cpp"
)

target_link_libraries(Assisi-GeometryImport
  PUBLIC
    Assisi::Geometry
  PRIVATE
    # fastgltf is an implementation detail of the glTF backend; it must not leak
    # to this library's consumers, so it is linked PRIVATE.
    fastgltf::fastgltf
    # Reading the image a heightmap is painted in.
    Assisi::ImageImport
)

add_library(Assisi::GeometryImport ALIAS Assisi-GeometryImport)

# The animation, blend space, heightmap, ground mask and placement list kinds load
# in every build; cooking a clip file parses glTF, the next two decode an image
# and the last reads text, so the cook steps link the import library a shipped
# game never does.
assisi_asset_kind(
  TARGET      Assisi-Geometry
  LOAD        src/AnimationKind.cpp src/BlendSpaceKind.cpp src/GroundMaskKind.cpp src/HeightmapKind.cpp
              src/PlacementListKind.cpp
  COOK        src/AnimationCook.cpp src/BlendSpaceCook.cpp src/GroundMaskCook.cpp src/HeightmapCook.cpp
              src/PlacementListCook.cpp
  COOK_TARGET Assisi-GeometryImport
)

# MaterialData and BlendSpace are AASSETs: reflectgen emits their
# AssetTypeRegistry registrations (serialize/deserialize for .amat and .ablnd).
# The generated OBJECT library inherits Geometry's include paths (and Core ->
# nlohmann_json) transitively.
assisi_reflect(
  TARGET Assisi-Geometry
  HEADERS
    include/Assisi/Geometry/MaterialData.hpp
    include/Assisi/Geometry/BlendSpace.hpp
    include/Assisi/Geometry/Spline.hpp
)

if (ASSISI_BUILD_TESTS)
  add_subdirectory(tests)
endif()
