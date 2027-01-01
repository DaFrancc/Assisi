/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Editor/SourceAssets.hpp>

#include <Assisi/Core/AssetDatabase.hpp>
#include <Assisi/Core/AssetSystem.hpp>
#include <Assisi/Core/CookedBlob.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Geometry/HeightmapImport.hpp>
#include <Assisi/Geometry/MaterialFile.hpp>
#include <Assisi/Geometry/MeshImporter.hpp>
#include <Assisi/Geometry/PlacementListImport.hpp>
#include <Assisi/Image/Compress.hpp>
#include <Assisi/Image/Decode.hpp>

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Assisi::Editor
{

namespace
{

/// A source file and the virtual path it was read from.
struct SourceFile
{
    std::string path;
    std::vector<std::byte> bytes;
};

/// The file of the asset @p id, which should be a @p kindName. Nullopt when
/// @p pathOf knows none or it cannot be read, and the log says which.
std::optional<SourceFile> ReadForCollision(const SourceCollisionSource::PathOf &pathOf, Core::AssetId id,
                                           std::string_view kindName)
{
    const std::optional<std::string> path = pathOf(id);
    if (!path)
    {
        Core::Log::Warn("Physics: {} {} cannot be read - no file has that id.", kindName, id.ToString());
        return std::nullopt;
    }
    std::expected<std::vector<std::byte>, Core::AssetError> bytes = Core::AssetSystem::ReadBinary(*path);
    if (!bytes)
    {
        Core::Log::Warn("Physics: '{}' cannot be read ({}).", *path, Core::ToString(bytes.error()));
        return std::nullopt;
    }
    return SourceFile{.path = *path, .bytes = *std::move(bytes)};
}

} // namespace

SourceAssetSource::SourceAssetSource(const Core::AssetDatabase &database) noexcept : _database(&database)
{
}

bool SourceAssetSource::UsedAsOtherThan(const Core::AssetId &id, Core::AssetKindId kind) const
{
    const std::optional<std::string> kindName = _database->KindNameOf(id);
    return kindName.has_value() && Core::AssetKindId{*kindName} != kind;
}

std::expected<Geometry::CookedMesh, Render::AssetLoadError> SourceAssetSource::LoadMesh(const Core::AssetId &id) const
{
    const std::optional<std::string> path = _database->PathFor(id);
    if (!path)
    {
        return std::unexpected(Render::AssetLoadError::UnknownAsset);
    }
    if (UsedAsOtherThan(id, Core::kMeshKind))
    {
        return std::unexpected(Render::AssetLoadError::Undecodable);
    }

    const Core::AssetDatabase &database = *_database;
    const Geometry::AssetIdResolver resolve = [&database](std::string_view texturePath)
                                              { return database.IdFor(texturePath).value_or(Core::AssetId{}); };
    std::expected<Geometry::MeshData, Geometry::MeshImportError> imported = Geometry::ImportMesh(*path, resolve);
    if (!imported)
    {
        return std::unexpected(imported.error() == Geometry::MeshImportError::ReadFailed
                                   ? Render::AssetLoadError::Unreadable
                                   : Render::AssetLoadError::Undecodable);
    }

    // What each slot draws with lives in the mesh's sidecar after import, not in
    // the import's own material table, which is only the default a `.amat` was
    // exploded from.
    Geometry::CookedMesh mesh;
    mesh.slotMaterials.reserve(imported->Materials.size());
    for (std::size_t slot = 0; slot < imported->Materials.size(); ++slot)
    {
        mesh.slotMaterials.push_back(database.SlotMaterial(id, static_cast<std::uint32_t>(slot)));
    }
    mesh.mesh = std::move(*imported);
    return mesh;
}

std::expected<Geometry::MaterialData, Render::AssetLoadError>
SourceAssetSource::LoadMaterial(const Core::AssetId &id) const
{
    const std::optional<std::string> path = _database->PathFor(id);
    if (!path)
    {
        return std::unexpected(Render::AssetLoadError::UnknownAsset);
    }
    const std::expected<std::string, Core::AssetError> text = Core::AssetSystem::ReadText(*path);
    if (!text)
    {
        return std::unexpected(Render::AssetLoadError::Unreadable);
    }
    std::expected<Geometry::MaterialData, Geometry::MaterialFileError> data = Geometry::DeserializeMaterial(*text);
    if (!data)
    {
        return std::unexpected(Render::AssetLoadError::Undecodable);
    }
    return std::move(*data);
}

std::expected<Image::DecodedImage, Render::AssetLoadError>
SourceAssetSource::LoadTexture(const Core::AssetId &id, Image::ColorSpace space, Image::PixelFormat format,
                               float alphaCutoff) const
{
    const std::optional<std::string> path = _database->PathFor(id);
    if (!path)
    {
        return std::unexpected(Render::AssetLoadError::UnknownAsset);
    }
    // The cook refuses a texture binding to a file used as something else; the
    // editor shows the same, rather than a texture the game will not have.
    if (UsedAsOtherThan(id, Core::kTextureKind))
    {
        return std::unexpected(Render::AssetLoadError::Undecodable);
    }
    std::expected<Image::DecodedImage, Core::AssetError> decoded = Image::DecodeTexture(*path, space, alphaCutoff);
    if (!decoded)
    {
        return std::unexpected(Render::AssetLoadError::Undecodable);
    }
    if (!Image::IsBlockCompressed(format))
    {
        return std::move(*decoded);
    }

    // The fast tier: this encode is one somebody is waiting on. The best one
    // belongs to the cook, which runs once and offline.
    std::expected<Image::DecodedImage, Core::AssetError> compressed =
        Image::Compress(*decoded, format, Image::CompressQuality::Fast);
    if (!compressed)
    {
        return std::unexpected(Render::AssetLoadError::Undecodable);
    }
    return std::move(*compressed);
}

std::expected<std::vector<std::byte>, Render::AssetLoadError>
SourceAssetSource::LoadShader(std::string_view vpath) const
{
    std::expected<std::vector<std::byte>, Core::AssetError> spirv = Core::AssetSystem::ReadBinary(vpath);
    if (!spirv)
    {
        return std::unexpected(Render::AssetLoadError::Unreadable);
    }
    return std::move(*spirv);
}

std::expected<Core::AssetId, Render::AssetLoadError> SourceAssetSource::Resolve(std::string_view vpath) const
{
    const std::optional<Core::AssetId> id = _database->IdFor(vpath);
    if (!id)
    {
        return std::unexpected(Render::AssetLoadError::UnknownAsset);
    }
    return *id;
}

std::string SourceAssetSource::Describe(const Core::AssetId &id) const
{
    return _database->PathFor(id).value_or(id.ToString());
}

std::optional<Geometry::CollisionModel> SourceCollisionSource::Load(Core::AssetId id) const
{
    const std::optional<std::string> path = _pathOf(id);
    if (!path)
    {
        Core::Log::Warn("Physics: model {} cannot be read - no file has that id.", id.ToString());
        return std::nullopt;
    }
    std::expected<Geometry::MeshData, Geometry::MeshImportError> imported = Geometry::ImportMesh(*path);
    if (!imported)
    {
        Core::Log::Warn("Physics: '{}' cannot be read as a model ({}).", *path, Geometry::ToString(imported.error()));
        return std::nullopt;
    }
    Geometry::EnsureSubMeshTables(*imported);
    return Geometry::CollisionModelOf(*imported);
}

std::optional<Geometry::Heightmap> SourceCollisionSource::LoadHeightmap(Core::AssetId id) const
{
    const std::optional<SourceFile> file = ReadForCollision(_pathOf, id, Geometry::kHeightmapKindName);
    if (!file)
    {
        return std::nullopt;
    }
    std::expected<Geometry::Heightmap, Core::AssetError> heightmap = Geometry::ImportHeightmap(file->bytes);
    if (!heightmap)
    {
        Core::Log::Warn("Physics: '{}' cannot be read as a heightmap ({}).", file->path,
                        Core::ToString(heightmap.error()));
        return std::nullopt;
    }
    return std::move(*heightmap);
}

std::optional<Geometry::PlacementList> SourceCollisionSource::LoadPlacementList(Core::AssetId id) const
{
    const std::optional<SourceFile> file = ReadForCollision(_pathOf, id, Geometry::kPlacementListKindName);
    if (!file)
    {
        return std::nullopt;
    }
    std::string problem;
    std::expected<Geometry::PlacementList, Core::AssetError> list = Geometry::ImportPlacementList(file->bytes, problem);
    if (!list)
    {
        Core::Log::Warn("Physics: '{}' cannot be read as a placement list: {}", file->path, problem);
        return std::nullopt;
    }
    return std::move(*list);
}

} // namespace Assisi::Editor
