/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file TestCookedAssets.cpp
/// @brief The cooked asset source hands back what the cook wrote, and says which
/// of "not there", "not readable" and "not that kind of asset" a failure is.

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <vector>

#include <Assisi/App/CookedAssets.hpp>
#include <Assisi/App/World.hpp>
#include <Assisi/Core/AssetProvider.hpp>
#include <Assisi/Core/BitStream.hpp>
#include <Assisi/Core/CookedBlob.hpp>
#include <Assisi/Core/CookedPayload.hpp>
#include <Assisi/Core/InternedString.hpp>
#include <Assisi/Core/Reflect/AssetTypeRegistry.hpp>
#include <Assisi/ECS/PlacedMeshes.hpp>
#include <Assisi/ECS/Terrain.hpp>
#include <Assisi/ECS/Transform.hpp>
#include <Assisi/Geometry/CookedMesh.hpp>
#include <Assisi/Geometry/Heightmap.hpp>
#include <Assisi/Geometry/MaterialData.hpp>
#include <Assisi/Geometry/MeshData.hpp>
#include <Assisi/Geometry/MeshValidate.hpp>
#include <Assisi/Geometry/PlacementList.hpp>
#include <Assisi/Image/CookedTexture.hpp>
#include <Assisi/Physics/PhysicsComponents.hpp>
#include <Assisi/Physics/PhysicsWorld.hpp>

using namespace Assisi;

namespace
{

/// Cooked blobs by path, held in memory: a pak without the file.
class MemoryProvider final : public Core::AssetProvider
{
  public:
    Core::AssetId Add(std::string_view vpath, std::vector<std::byte> bytes)
    {
        const Core::AssetId id = Core::DerivedAssetId(vpath);
        _blobs[id] = std::move(bytes);
        return id;
    }

    [[nodiscard]] std::expected<std::vector<std::byte>, Core::AssetError> Open(Core::AssetId id) const override
    {
        const auto found = _blobs.find(id);
        if (found == _blobs.end())
        {
            return std::unexpected(Core::AssetErrorCode::UnknownAssetId);
        }
        return found->second;
    }

    [[nodiscard]] std::expected<Core::AssetId, Core::AssetError> Resolve(std::string_view vpath) const override
    {
        const Core::AssetId id = Core::DerivedAssetId(vpath);
        if (!_blobs.contains(id))
        {
            return std::unexpected(Core::AssetErrorCode::UnknownAssetId);
        }
        return id;
    }

  private:
    std::unordered_map<Core::AssetId, std::vector<std::byte>> _blobs;
};

std::vector<std::byte> Bytes(const Core::BitWriter &writer)
{
    const std::span<const std::byte> bytes = writer.Data();
    return {bytes.begin(), bytes.end()};
}

/// One triangle, one submesh, one slot.
Geometry::MeshData Triangle()
{
    Geometry::MeshData mesh;
    mesh.Vertices.push_back(Geometry::Vertex{.Position = {0.f, 0.f, 0.f}});
    mesh.Vertices.push_back(Geometry::Vertex{.Position = {1.f, 0.f, 0.f}});
    mesh.Vertices.push_back(Geometry::Vertex{.Position = {0.f, 1.f, 0.f}});
    mesh.Indices = {0, 1, 2};
    mesh.Materials.resize(1);
    Geometry::EnsureSubMeshTables(mesh);
    Geometry::EnsureMeshBounds(mesh);
    return mesh;
}

/// A 4x4 BC7 image with its full mip chain.
Image::DecodedImage Bc7Chain()
{
    constexpr std::uint32_t kEdge = 4;
    constexpr std::size_t kBc7BlockBytes = 16;
    constexpr std::size_t kLevels = 3; // 4x4, 2x2 and 1x1 texels, one block each.

    Image::DecodedImage image;
    image.width = kEdge;
    image.height = kEdge;
    image.format = Image::PixelFormat::Bc7;
    image.colorSpace = Image::ColorSpace::Srgb;
    for (std::size_t level = 0; level < kLevels; ++level)
    {
        image.mips.emplace_back(kBc7BlockBytes, static_cast<unsigned char>(level + 1));
    }
    return image;
}

} // namespace

TEST_CASE("The cooked asset source reads each kind of blob the cook writes")
{
    MemoryProvider provider;
    const App::CookedAssetSource source(provider);

    const Core::AssetId materialId = Core::DerivedAssetId("materials/red.amat");
    {
        Core::BitWriter writer;
        Geometry::WriteCookedMesh(writer, Triangle(), std::array{materialId});
        (void)provider.Add("meshes/tri.glb", Bytes(writer));
    }
    {
        Geometry::MaterialData material;
        material.RoughnessFactor = 0.25f;
        const Core::Reflect::AssetTypeMeta *meta =
            Core::Reflect::AssetTypeRegistry::Instance().Find(std::type_index(typeid(Geometry::MaterialData)));
        REQUIRE(meta != nullptr);
        Core::BitWriter writer;
        REQUIRE(Core::WriteReflectedBlob(writer, *meta, &material));
        (void)provider.Add("materials/red.amat", Bytes(writer));
    }
    {
        Core::BitWriter writer;
        Image::WriteCookedTexture(writer, Bc7Chain());
        (void)provider.Add("textures/red.png", Bytes(writer));
    }
    constexpr std::array kSpirv{std::byte{0x03}, std::byte{0x02}, std::byte{0x23}, std::byte{0x07}};
    {
        Core::BitWriter writer;
        Core::WriteShaderBlob(writer, kSpirv);
        (void)provider.Add("shaders/mesh.vert.spv", Bytes(writer));
    }

    const auto mesh = source.LoadMesh(Core::DerivedAssetId("meshes/tri.glb"));
    REQUIRE(mesh.has_value());
    CHECK(mesh->mesh.Indices.size() == 3);
    REQUIRE(mesh->slotMaterials.size() == 1);
    CHECK(mesh->slotMaterials.front() == materialId);

    const auto material = source.LoadMaterial(materialId);
    REQUIRE(material.has_value());
    CHECK(material->RoughnessFactor == doctest::Approx(0.25f));

    // Asked for as linear RGBA, and handed back as cooked: the cook chose the
    // format from the channel, and a load does no encode.
    const auto texture = source.LoadTexture(Core::DerivedAssetId("textures/red.png"), Image::ColorSpace::Linear,
                                            Image::PixelFormat::Rgba8, /*alphaCutoff=*/ 0.f);
    REQUIRE(texture.has_value());
    CHECK(texture->format == Image::PixelFormat::Bc7);
    CHECK(texture->colorSpace == Image::ColorSpace::Srgb);
    CHECK(texture->mips.size() == 3);

    const auto shader = source.LoadShader("shaders/mesh.vert.spv");
    REQUIRE(shader.has_value());
    CHECK(std::ranges::equal(*shader, kSpirv));
}

TEST_CASE("The cooked asset source tells a missing asset from one of the wrong kind")
{
    MemoryProvider provider;
    const App::CookedAssetSource source(provider);

    constexpr std::array kSpirv{std::byte{0x03}, std::byte{0x02}};
    Core::BitWriter writer;
    Core::WriteShaderBlob(writer, kSpirv);
    const Core::AssetId shaderId = provider.Add("shaders/mesh.vert.spv", Bytes(writer));

    const auto missing = source.LoadMesh(Core::DerivedAssetId("meshes/none.glb"));
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error() == Render::AssetLoadError::UnknownAsset);

    const auto missingShader = source.LoadShader("shaders/none.frag.spv");
    REQUIRE_FALSE(missingShader.has_value());
    CHECK(missingShader.error() == Render::AssetLoadError::UnknownAsset);

    const auto notAMesh = source.LoadMesh(shaderId);
    REQUIRE_FALSE(notAMesh.has_value());
    CHECK(notAMesh.error() == Render::AssetLoadError::Undecodable);

    const auto notAMaterial = source.LoadMaterial(shaderId);
    REQUIRE_FALSE(notAMaterial.has_value());
    CHECK(notAMaterial.error() == Render::AssetLoadError::Undecodable);

    const auto notATexture =
        source.LoadTexture(shaderId, Image::ColorSpace::Srgb, Image::PixelFormat::Bc7, /*alphaCutoff=*/ 0.f);
    REQUIRE_FALSE(notATexture.has_value());
    CHECK(notATexture.error() == Render::AssetLoadError::Undecodable);
}

TEST_CASE("The cooked collision source reads the heightmap the cook writes, and nothing else as one")
{
    constexpr uint32_t kSize = 33u;
    std::vector<uint16_t> heights(static_cast<std::size_t>(kSize) * kSize);
    for (std::size_t index = 0; index < heights.size(); ++index)
    {
        heights[index] = static_cast<uint16_t>(index * 7u);
    }
    const std::expected<Geometry::Heightmap, Core::AssetError> map = Geometry::MakeHeightmap(heights, kSize);
    REQUIRE(map.has_value());

    MemoryProvider provider;
    Core::BitWriter writer;
    Core::WriteCookedHeader(writer, Geometry::kHeightmapKind);
    writer.WriteBytes(Geometry::WriteHeightmap(*map));
    const Core::AssetId id = provider.Add("heightmaps/hill.png", Bytes(writer));
    Core::BitWriter shader;
    Core::WriteShaderBlob(shader, std::array{std::byte{0x03}});
    const Core::AssetId shaderId = provider.Add("shaders/mesh.vert.spv", Bytes(shader));

    App::CookedCollisionSource source;
    CHECK_FALSE(source.LoadHeightmap(id).has_value());
    source.Read(provider);
    const std::optional<Geometry::Heightmap> read = source.LoadHeightmap(id);
    REQUIRE(read.has_value());
    CHECK(read->size == kSize);
    CHECK(read->heights == heights);
    CHECK_FALSE(source.LoadHeightmap(shaderId).has_value());
    CHECK_FALSE(source.LoadHeightmap(Core::DerivedAssetId("heightmaps/none.png")).has_value());
}

TEST_CASE("A world with no renderer has the ground of a cooked heightmap, and things rest on it")
{
    constexpr uint32_t kSize = 65u;
    constexpr uint16_t kHalfway = 32768u;
    const std::expected<Geometry::Heightmap, Core::AssetError> map =
        Geometry::MakeHeightmap(std::vector<uint16_t>(static_cast<std::size_t>(kSize) * kSize, kHalfway), kSize);
    REQUIRE(map.has_value());
    MemoryProvider provider;
    Core::BitWriter writer;
    Core::WriteCookedHeader(writer, Geometry::kHeightmapKind);
    writer.WriteBytes(Geometry::WriteHeightmap(*map));
    const Core::AssetId id = provider.Add("heightmaps/plain.png", Bytes(writer));
    App::CookedCollisionSource source;
    source.Read(provider);

    App::World world{source};
    const ECS::Entity ground = world.scene.Create();
    REQUIRE(world.scene.Add(ground, ECS::Transform{}) != nullptr);
    REQUIRE(world.scene.Add(ground, ECS::Terrain{.heightmap = id, .width = 64.f, .lowest = -4.f, .highest = 6.f}) !=
            nullptr);
    Physics::Collider solid;
    solid.shape = Physics::ColliderShape::Terrain;
    REQUIRE(world.scene.Add(ground, solid) != nullptr);

    const ECS::Entity box = world.scene.Create();
    REQUIRE(world.scene.Add(box, ECS::Transform{.position = {3.0, 4.0, 5.0}}) != nullptr);
    REQUIRE(world.scene.Add(box, Physics::Collider{}) != nullptr);
    REQUIRE(world.scene.Add(box, Physics::RigidBody{}) != nullptr);

    constexpr float kStep = 1.f / 60.f;
    constexpr int32_t kSettleSteps = 180;
    for (int32_t step = 0; step < kSettleSteps; ++step)
    {
        world.physics.Update(kStep);
    }
    // Halfway from -4 to 6, and half the box above that.
    CHECK(world.scene.Get<ECS::Transform>(box)->position.y == doctest::Approx(1.5).epsilon(0.02));
}

TEST_CASE("The cooked collision source reads the placement list the cook writes, and nothing else as one")
{
    Geometry::Placement far;
    far.position = glm::vec3(200.f, 0.f, 0.f);
    far.kind = 1u;
    Geometry::Placement near;
    near.size = 2.f;
    const std::expected<Geometry::PlacementList, Core::AssetError> list =
        Geometry::MakePlacementList({"pine", "rock"}, {far, near});
    REQUIRE(list.has_value());

    MemoryProvider provider;
    Core::BitWriter writer;
    Core::WriteCookedHeader(writer, Geometry::kPlacementListKind);
    writer.WriteBytes(Geometry::WritePlacementList(*list));
    const Core::AssetId id = provider.Add("placements/forest.aplc", Bytes(writer));
    Core::BitWriter shader;
    Core::WriteShaderBlob(shader, std::array{std::byte{0x03}});
    const Core::AssetId shaderId = provider.Add("shaders/mesh.vert.spv", Bytes(shader));

    App::CookedCollisionSource source;
    CHECK_FALSE(source.LoadPlacementList(id).has_value());
    source.Read(provider);
    const std::optional<Geometry::PlacementList> read = source.LoadPlacementList(id);
    REQUIRE(read.has_value());
    CHECK(read->kinds == list->kinds);
    REQUIRE(read->places.size() == 2u);
    CHECK(read->placements[read->places[0]].position == far.position);
    CHECK(read->placements[read->places[1]].size == near.size);
    CHECK_FALSE(source.LoadPlacementList(shaderId).has_value());
    CHECK_FALSE(source.LoadHeightmap(id).has_value());
}

TEST_CASE("A world with no renderer has the solid trees of a cooked list")
{
    // A metre across and 8 m high.
    constexpr float kHalf = 0.5f;
    constexpr float kHeight = 8.f;
    Geometry::MeshData trunk;
    for (const float y : {0.f, kHeight})
    {
        for (const float x : {-kHalf, kHalf})
        {
            for (const float z : {-kHalf, kHalf})
            {
                Geometry::Vertex corner{};
                corner.Position = glm::vec3(x, y, z);
                trunk.Vertices.push_back(corner);
            }
        }
    }
    trunk.Indices = {0u, 1u, 2u, 4u, 5u, 6u};
    Geometry::EnsureSubMeshTables(trunk);

    Geometry::Placement tree;
    tree.position = glm::vec3(3.f, 0.f, 0.f);
    const std::expected<Geometry::PlacementList, Core::AssetError> list =
        Geometry::MakePlacementList({"pine"}, {Geometry::Placement{}, tree});
    REQUIRE(list.has_value());

    MemoryProvider provider;
    Core::BitWriter meshWriter;
    Geometry::WriteCookedMesh(meshWriter, trunk, std::array<Core::AssetId, 1>{});
    const Core::AssetId meshId = provider.Add("models/trunk.gltf", Bytes(meshWriter));
    Core::BitWriter listWriter;
    Core::WriteCookedHeader(listWriter, Geometry::kPlacementListKind);
    listWriter.WriteBytes(Geometry::WritePlacementList(*list));
    const Core::AssetId listId = provider.Add("placements/forest.aplc", Bytes(listWriter));
    App::CookedCollisionSource source;
    source.Read(provider);

    App::World world{source};
    const ECS::Entity forest = world.scene.Create();
    REQUIRE(world.scene.Add(forest, ECS::Transform{}) != nullptr);
    REQUIRE(world.scene.Add(forest, ECS::PlacedMeshes{.list = listId,
                                                      .models = {ECS::PlacedModel{.kind = Core::InternedString("pine"),
                                                                                  .collisionAsset = meshId}}}) !=
            nullptr);
    Physics::Collider solid;
    solid.shape = Physics::ColliderShape::Placed;
    REQUIRE(world.scene.Add(forest, solid) != nullptr);
    world.physics.Reconcile();

    const std::optional<Physics::QueryHit> hit =
        world.physics.CastRay({3.0, 1.0, 5.0}, {0.f, 0.f, -10.f}, Physics::CollisionFilter{}, ECS::NullEntity);
    REQUIRE(hit.has_value());
    CHECK(hit->entity == forest);
    CHECK(hit->placed == 1u);
}
