/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/App/LevelRuntime.hpp>

#include <Assisi/App/ContentSet.hpp>
#include <Assisi/App/SystemCatalog.hpp>
#include <Assisi/App/World.hpp>
#include <Assisi/Core/AssetIdJson.hpp>
#include <Assisi/Core/AssetPath.hpp>
#include <Assisi/Core/AssetSystem.hpp>
#include <Assisi/Core/ContentHash.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Core/PakProvider.hpp>
#include <Assisi/ECS/Hierarchy.hpp>
#include <Assisi/NetSync/NetComponents.hpp>
#include <Assisi/Runtime/AssetResolve.hpp>
#include <Assisi/Runtime/Blueprint.hpp>
#include <Assisi/Runtime/SceneRenderer.hpp>
#include <Assisi/Runtime/SceneSerializer.hpp>
#include <Assisi/Runtime/TerrainGather.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace Assisi::App
{

void RebindSceneAssetsAndPhysics(ECS::Scene &scene, Render::AssetCache &cache, Physics::PhysicsWorld &physics)
{
    Runtime::ResolveSceneAssets(scene, cache);
    (void)BuildSceneBodies(scene, physics);
}

namespace
{

/// The half of a load that is the same whichever way the bytes arrived.
void FinishLoad(World &world, const LevelServices &services, AssetCacheReset reset)
{
    if (reset == AssetCacheReset::ClearFirst)
    {
        // New asset set, and nothing else resident: drop the old cache and evict
        // the mesh pass's binding sets (they key on raw texture pointers we're
        // about to free) before re-resolving. With another world alive this would
        // dangle its resolved pointers, which is why it is a caller's choice.
        services.cache.Clear();
        services.renderer.InvalidateAssetBindings();
    }

    // Whatever the shadow selectors were holding described the level that was
    // here: cascades full of that geometry's depth, under a sun the incoming
    // level's clock may put somewhere else entirely. A level that loads at a set
    // hour is a jump like any other, and this is where it is one.
    services.renderer.OnSceneReplaced();

    RebindSceneAssetsAndPhysics(world.scene, services.cache, world.physics);

    // The resolve above only asked for the assets; what it drew with is
    // placeholders. Marked streaming so the next upgrade pass resolves again
    // even when every load finished before it looked: a level whose materials
    // have no textures loads them within a frame, and without this keeps the
    // fallback white until something else happens to load.
    world.streamingPending = true;
}

} // namespace

Runtime::LevelResult LoadLevel(World &world, std::string_view virtualPath, const LevelServices &services,
                               const LevelLoadOptions &options)
{
    // Before the load, not after: the load *fills* the cache, and the member list
    // it caches is what resolves a BlueprintMember's index back to a name for the
    // rest of the level's life. ClearFirst means "the old asset set is gone",
    // which is exactly when the old level's blueprints stop being wanted.
    if (options.reset == AssetCacheReset::ClearFirst)
        Runtime::ClearBlueprintCache();

    // Passed straight out rather than flattened to a bool: the deserializer knows
    // exactly what was wrong with the file and this is the only thing between it
    // and the caller. A bool discards that reason and leaves every caller logging
    // "failed to load".
    const Runtime::LevelResult loaded = Runtime::SceneSerializer::LoadFromFile(
        world.scene, virtualPath, {.header = options.header, .instances = &world.instances});
    if (!loaded)
        return loaded;

    FinishLoad(world, services, options.reset);
    return {};
}

Runtime::LevelResult LoadLevelFile(World &world, const std::filesystem::path &path, const LevelServices &services,
                                   const LevelLoadOptions &options)
{
    if (options.reset == AssetCacheReset::ClearFirst)
        Runtime::ClearBlueprintCache();

    const Runtime::LevelResult loaded = Runtime::SceneSerializer::LoadFromDisk(
        world.scene, path, {.header = options.header, .instances = &world.instances});
    if (!loaded)
        return loaded;

    FinishLoad(world, services, options.reset);
    return {};
}

Runtime::LevelResult LoadLevelSim(World &world, std::string_view virtualPath)
{
    const Runtime::LevelResult loaded =
        Runtime::SceneSerializer::LoadFromFile(world.scene, virtualPath, {.instances = &world.instances});
    if (!loaded)
        return loaded;

    (void)BuildSceneBodies(world.scene, world.physics);
    return {};
}

void UpgradeStreamingAssets(ECS::Scene &scene, Render::AssetCache &cache, Runtime::SceneRenderer *renderer,
                            bool &wereLoading)
{
    // Re-resolve while loads are pending, and for one frame after the last one
    // finishes so the final result is picked up.
    if (wereLoading || cache.HasPendingLoads())
    {
        Runtime::ResolveSceneAssets(scene, cache);

        // Sampled AFTER the resolve, and that ordering is the whole meaning of
        // the flag: a mesh's materials are only requested once its slot table
        // exists, so the resolve that finally lands a mesh is also the one that
        // asks for its materials. Sampling first reports nothing pending on that
        // very frame, with the materials about to be requested — harmless for
        // upgrading a placeholder, wrong for anything that treats false as
        // "finished".
        //
        // False therefore means: the last resolve pass requested nothing that is
        // still in flight. Every mesh is resident or has fallen back, so every
        // slot table existed, so every material was asked for and has settled too.
        const bool groundLoading = renderer != nullptr && renderer->GroundLoading(scene);
        wereLoading = cache.HasPendingLoads() || groundLoading;
    }
}

namespace
{

/// The hash a peer compares for the level at @p virtualPath, or why there is none.
///
/// From the package's index when running from one, where the level has no file
/// to read; from the normalized source text otherwise.
std::expected<std::uint64_t, JoinLevelError> VirtualLevelHash(std::string_view virtualPath)
{
    if (const Core::PakProvider *package = ContentPackage(); package != nullptr)
    {
        const Core::PakEntry *entry = package->Find(virtualPath);
        if (entry == nullptr)
        {
            return std::unexpected(JoinLevelError::Unresolvable);
        }
        return entry->contentHash;
    }

    const std::expected<std::filesystem::path, Core::AssetError> resolved = Core::AssetSystem::Resolve(virtualPath);
    if (!resolved)
    {
        return std::unexpected(JoinLevelError::Unresolvable);
    }

    // Resolving says where the file *would* be, not that it is there, so absence
    // is checked here. Kept apart from Unreadable because the two ask different
    // things of whoever is joining: fetch the level, versus fix your disk.
    std::error_code ec;
    if (!std::filesystem::exists(*resolved, ec) || ec)
    {
        return std::unexpected(JoinLevelError::Unresolvable);
    }

    const std::optional<std::uint64_t> hash = Core::HashTextFileNormalized(*resolved);
    if (!hash)
    {
        return std::unexpected(JoinLevelError::Unreadable);
    }
    return *hash;
}

} // namespace

std::optional<std::uint64_t> HashLevelFile(std::string_view virtualPath)
{
    const std::expected<std::uint64_t, JoinLevelError> hash = VirtualLevelHash(virtualPath);
    return hash ? std::optional<std::uint64_t>{*hash} : std::nullopt;
}

std::string JoinLevelErrorMessage(JoinLevelError error, std::string_view path)
{
    switch (error)
    {
    case JoinLevelError::NoLevel:
        return "the host is not running a level file, so there is no world to build here.";
    case JoinLevelError::Unresolvable:
        return "this build has no '" + std::string{path} + "'; get the level from the host and retry.";
    case JoinLevelError::Unreadable:
        return "cannot read '" + std::string{path} + "'.";
    case JoinLevelError::ContentMismatch:
        return "your copy of '" + std::string{path} +
               "' differs from the host's; sync the file from the host and "
               "retry.";
    case JoinLevelError::SystemsMissing:
        return "'" + std::string{path} + "' names a system this build does not declare.";
    }
    return "the host's level cannot be built here.";
}

std::expected<void, JoinLevelError> CheckJoinLevel(const NetSync::LevelIdentity &level)
{
    std::expected<std::uint64_t, JoinLevelError> localHash = std::unexpected(JoinLevelError::NoLevel);
    switch (level.addressing)
    {
    case NetSync::LevelAddressing::None:
        return std::unexpected(JoinLevelError::NoLevel);
    case NetSync::LevelAddressing::Virtual:
        localHash = VirtualLevelHash(level.path);
        break;
    case NetSync::LevelAddressing::AbsolutePath:
    {
        // A play-in-editor snapshot, written by a host on this machine. Nothing
        // about reading it needs a renderer, so no target has to refuse it.
        std::error_code ec;
        if (!std::filesystem::exists(level.path, ec) || ec)
        {
            return std::unexpected(JoinLevelError::Unresolvable);
        }
        const std::optional<std::uint64_t> hash = Core::HashTextFileNormalized(level.path);
        localHash = hash ? std::expected<std::uint64_t, JoinLevelError>{*hash}
                         : std::unexpected(JoinLevelError::Unreadable);
        break;
    }
    }
    if (!localHash)
    {
        return std::unexpected(localHash.error());
    }

    if (*localHash != level.contentHash)
    {
        // The two numbers only answer "are they different", which the caller's
        // message already says — so they go to the log and the message stays
        // something the player can act on.
        Core::Log::Error("Join: level content hash mismatch for '{}' - host {}, local {}.", level.path,
                         Core::ToHex64(level.contentHash), Core::ToHex64(*localHash));
        return std::unexpected(JoinLevelError::ContentMismatch);
    }

    // The hash proves the file is byte-identical to the host's, which says nothing
    // about whether *this* build declares the systems it names: an older target can
    // match the file exactly and still be unable to run it.
    // Read the way the file was found: a play-in-editor snapshot is outside the
    // asset root, where a virtual path cannot reach.
    const bool declared = level.addressing == NetSync::LevelAddressing::AbsolutePath
                              ? LevelFileSystemsAreDeclared(level.path)
                              : LevelSystemsAreDeclared(level.path);
    if (!declared)
    {
        return std::unexpected(JoinLevelError::SystemsMissing);
    }

    return {};
}

StrippedEntities StripReplicatedEntities(ECS::Scene &scene)
{
    StrippedEntities stripped;

    std::vector<ECS::Entity> doomed;
    scene.ForEachEntity(
        [&](ECS::Entity entity)
        {
            if (scene.Has<NetSync::Replicated>(entity))
                doomed.push_back(entity);
        });

    // The world's physics follows: each body goes on its next reconcile.
    for (const ECS::Entity entity : doomed)
    {
        scene.Destroy(entity);
    }
    scene.FlushDestroyed();

    // A child of a stripped entity now holds a dead parent handle. Left alone,
    // transform propagation reads it as a root and places it at its *local* pose —
    // a decoration adrift from what it decorated, in a world that otherwise looks
    // right. Dropping the link says the same thing honestly.
    std::vector<ECS::Entity> orphans;
    scene.ForEachEntity(
        [&](ECS::Entity entity)
        {
            const auto *parent = scene.Get<ECS::Parent>(entity);
            if (parent != nullptr && !scene.IsAlive(parent->parent))
                orphans.push_back(entity);
        });
    for (const ECS::Entity entity : orphans)
        scene.Remove<ECS::Parent>(entity);

    stripped.entities = doomed.size();
    stripped.orphans = orphans.size();
    return stripped;
}

} // namespace Assisi::App
