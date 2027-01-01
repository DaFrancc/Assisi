/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/App/CookedAssets.hpp>

#include <Assisi/Core/AssetProvider.hpp>
#include <Assisi/Core/BitStream.hpp>
#include <Assisi/Core/ConfigReader.hpp>
#include <Assisi/Core/CookedBlob.hpp>
#include <Assisi/Core/CookedPayload.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Image/CookedTexture.hpp>
#include <Assisi/Mondrian/FontReader.hpp>
#include <Assisi/Mondrian/ScreenReader.hpp>
#include <Assisi/Mondrian/SpriteSheetReader.hpp>
#include <Assisi/Mondrian/StringTableReader.hpp>
#include <Assisi/Mondrian/ThemeReader.hpp>
#include <Assisi/Runtime/CookedScene.hpp>
#include <Assisi/Runtime/SceneSerializer.hpp>

#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <typeindex>
#include <utility>
#include <vector>

namespace Assisi::App
{

namespace
{

Render::AssetLoadError FromAssetError(Core::AssetError error) noexcept
{
    return error == Core::AssetErrorCode::UnknownAssetId ? Render::AssetLoadError::UnknownAsset
                                                         : Render::AssetLoadError::Unreadable;
}

/// The cooked asset @p id of the kind named @p kindName, out of its payload by
/// @p read. Nullopt when there is none, it is of another kind or it cannot be
/// read, and the log says which.
template <typename Asset>
std::optional<Asset> ReadForCollision(const Core::AssetProvider *provider, Core::AssetId id, std::string_view kindName,
                                      std::expected<Asset, Core::AssetError> (*read)(std::span<const std::byte>))
{
    if (provider == nullptr)
    {
        Core::Log::Warn("Physics: {} {} cannot be read - no content package is mounted.", kindName, id.ToString());
        return std::nullopt;
    }
    const std::expected<std::vector<std::byte>, Core::AssetError> bytes = provider->Open(id);
    if (!bytes)
    {
        Core::Log::Warn("Physics: {} {} cannot be read ({}).", kindName, id.ToString(), Core::ToString(bytes.error()));
        return std::nullopt;
    }
    Core::BitReader reader{*bytes};
    const std::expected<Core::AssetKindId, Core::CookedBlobError> kind = Core::ReadCookedHeader(reader);
    if (!kind || *kind != Core::AssetKindId{kindName})
    {
        Core::Log::Warn("Physics: asset {} is not a {}.", id.ToString(), kindName);
        return std::nullopt;
    }
    std::expected<Asset, Core::AssetError> asset =
        read(std::span<const std::byte>{*bytes}.subspan(Core::kCookedHeaderBytes));
    if (!asset)
    {
        Core::Log::Warn("Physics: {} {} cannot be read ({}).", kindName, id.ToString(), Core::ToString(asset.error()));
        return std::nullopt;
    }
    return *std::move(asset);
}

} // namespace

void InstallCookedReaders(const Core::AssetProvider &provider)
{
    (void)Runtime::SceneSerializer::SetDocumentReader([&provider](std::string_view vpath)
                                                      { return Runtime::ReadCookedDocument(provider, vpath); });
    (void)Core::SetConfigReader([&provider](std::string_view vpath, std::type_index type, void *instance)
                                { return Core::ReadCookedConfig(provider, vpath, type, instance); });
    (void)Mondrian::SetFontReader([&provider](std::string_view vpath)
                                  { return Mondrian::ReadCookedFont(provider, vpath); });
    (void)Mondrian::SetScreenReader([&provider](std::string_view vpath)
                                    { return Mondrian::ReadCookedScreen(provider, vpath); });
    (void)Mondrian::SetScreenIdReader([&provider](Core::AssetId id)
                                      { return Mondrian::ReadCookedScreen(provider, id); });
    (void)Mondrian::SetStringTableReader([&provider](std::string_view vpath)
                                         { return Mondrian::ReadCookedStringTable(provider, vpath); });
    (void)Mondrian::SetThemeReader([&provider](std::string_view vpath)
                                   { return Mondrian::ReadCookedTheme(provider, vpath); });
    (void)Mondrian::SetSpriteSheetReader([&provider](std::string_view vpath)
                                         { return Mondrian::ReadCookedSpriteSheet(provider, vpath); });
}

void RemoveCookedReaders()
{
    (void)Runtime::SceneSerializer::SetDocumentReader({});
    (void)Core::SetConfigReader({});
    (void)Mondrian::SetFontReader({});
    (void)Mondrian::SetScreenReader({});
    (void)Mondrian::SetScreenIdReader({});
    (void)Mondrian::SetStringTableReader({});
    (void)Mondrian::SetThemeReader({});
    (void)Mondrian::SetSpriteSheetReader({});
}

CookedAssetSource::CookedAssetSource(const Core::AssetProvider &provider) noexcept : _provider(&provider)
{
}

std::expected<Geometry::CookedMesh, Render::AssetLoadError> CookedAssetSource::LoadMesh(const Core::AssetId &id) const
{
    const std::expected<std::vector<std::byte>, Core::AssetError> bytes = _provider->Open(id);
    if (!bytes)
    {
        return std::unexpected(FromAssetError(bytes.error()));
    }
    std::expected<Geometry::CookedMesh, Geometry::CookedMeshError> mesh = Geometry::ReadCookedMesh(*bytes);
    if (!mesh)
    {
        return std::unexpected(Render::AssetLoadError::Undecodable);
    }
    return std::move(*mesh);
}

std::expected<Geometry::MaterialData, Render::AssetLoadError> CookedAssetSource::LoadMaterial(
    const Core::AssetId &id) const
{
    const std::expected<std::vector<std::byte>, Core::AssetError> bytes = _provider->Open(id);
    if (!bytes)
    {
        return std::unexpected(FromAssetError(bytes.error()));
    }
    std::expected<Geometry::MaterialData, Core::CookedPayloadError> material =
        Core::ReadReflectedBlob<Geometry::MaterialData>(*bytes);
    if (!material)
    {
        return std::unexpected(Render::AssetLoadError::Undecodable);
    }
    return std::move(*material);
}

std::expected<Image::DecodedImage, Render::AssetLoadError> CookedAssetSource::LoadTexture(const Core::AssetId &id,
                                                                                          Image::ColorSpace,
                                                                                          Image::PixelFormat,
                                                                                          float /*alphaCutoff*/) const
{
    const std::expected<std::vector<std::byte>, Core::AssetError> bytes = _provider->Open(id);
    if (!bytes)
    {
        return std::unexpected(FromAssetError(bytes.error()));
    }
    std::expected<Image::DecodedImage, Image::CookedTextureError> image = Image::ReadCookedTexture(*bytes);
    if (!image)
    {
        return std::unexpected(Render::AssetLoadError::Undecodable);
    }
    return std::move(*image);
}

std::expected<std::vector<std::byte>, Render::AssetLoadError> CookedAssetSource::LoadShader(
    std::string_view vpath) const
{
    const std::expected<Core::AssetId, Render::AssetLoadError> id = Resolve(vpath);
    if (!id)
    {
        return std::unexpected(id.error());
    }
    const std::expected<std::vector<std::byte>, Core::AssetError> bytes = _provider->Open(*id);
    if (!bytes)
    {
        return std::unexpected(FromAssetError(bytes.error()));
    }
    std::expected<std::vector<std::byte>, Core::CookedPayloadError> spirv = Core::ReadShaderBlob(*bytes);
    if (!spirv)
    {
        return std::unexpected(Render::AssetLoadError::Undecodable);
    }
    return std::move(*spirv);
}

std::expected<Core::AssetId, Render::AssetLoadError> CookedAssetSource::Resolve(std::string_view vpath) const
{
    const std::expected<Core::AssetId, Core::AssetError> id = _provider->Resolve(vpath);
    if (!id)
    {
        return std::unexpected(FromAssetError(id.error()));
    }
    return *id;
}

std::string CookedAssetSource::Describe(const Core::AssetId &id) const
{
    return id.ToString();
}

std::optional<Geometry::CollisionModel> CookedCollisionSource::Load(Core::AssetId id) const
{
    if (_provider == nullptr)
    {
        Core::Log::Warn("Physics: model {} cannot be read - no content package is mounted.", id.ToString());
        return std::nullopt;
    }
    const std::expected<std::vector<std::byte>, Core::AssetError> bytes = _provider->Open(id);
    if (!bytes)
    {
        Core::Log::Warn("Physics: model {} cannot be read ({}).", id.ToString(), Core::ToString(bytes.error()));
        return std::nullopt;
    }
    const std::expected<Geometry::CookedMesh, Geometry::CookedMeshError> mesh = Geometry::ReadCookedMesh(*bytes);
    if (!mesh)
    {
        Core::Log::Warn("Physics: asset {} is not a model ({}).", id.ToString(), Geometry::ToString(mesh.error()));
        return std::nullopt;
    }
    return Geometry::CollisionModelOf(mesh->mesh);
}

std::optional<Geometry::Heightmap> CookedCollisionSource::LoadHeightmap(Core::AssetId id) const
{
    return ReadForCollision<Geometry::Heightmap>(_provider, id, Geometry::kHeightmapKindName, Geometry::ReadHeightmap);
}

std::optional<Geometry::PlacementList> CookedCollisionSource::LoadPlacementList(Core::AssetId id) const
{
    return ReadForCollision<Geometry::PlacementList>(_provider, id, Geometry::kPlacementListKindName,
                                                     Geometry::ReadPlacementList);
}

} // namespace Assisi::App
