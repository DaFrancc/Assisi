/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file AssetResolve.hpp
/// @brief Resolves MeshRenderer asset references (durable GUIDs) into the
///        transient GPU pointers the draw path reads.
///
/// SceneSerializer only deserializes component *data*; this is the step that
/// makes a loaded scene drawable. It runs after a level load or scene restore,
/// after an inspector/browser edit to a single entity, and per frame while
/// async loads are still streaming in (so placeholders upgrade in place).

#include <Assisi/ECS/SceneFwd.hpp>
#include <Assisi/Render/AssetCache.hpp>
#include <Assisi/Runtime/Components.hpp>

namespace Assisi::Runtime
{

/// @brief Resolves one MeshRenderer's transient GPU pointers (mesh and one
/// Material per mesh slot) from its durable GUIDs.
///
/// Each slot uses the entity's override when it has a non-nil entry, otherwise
/// the mesh's default for that slot, as the mesh loaded (AssetCache::SlotMaterial).
/// A primitive mesh has no slot table, so `materials` stays empty and the draw
/// path uses the cache's fallback. Safe to call repeatedly: while the cache is
/// still streaming, a null meshBuffer (billboard placeholder) or fallback
/// material upgrades in place on a later call (see ResolveSceneAssets).
///
/// Pass the entity's @p shown when it has one, so the slot it names shows its
/// texture; without it that slot shows its own material.
void ResolveMeshRendererAssets(MeshRenderer &meshRenderer, Render::AssetCache &cache,
                               const SurfaceTexture *shown = nullptr);

/// @brief ResolveMeshRendererAssets over every MeshRenderer in @p scene, and
/// the material of every Terrain asked for.
///
/// The whole-scene pass used after the scene's entities were replaced
/// wholesale (level load, play-session restore) and by the streaming upgrade
/// loop while loads are in flight.
void ResolveSceneAssets(ECS::Scene &scene, Render::AssetCache &cache);

/// @brief Nulls every MeshRenderer's resolved GPU pointers in @p scene, leaving
/// the durable asset ids alone.
///
/// The inverse of ResolveSceneAssets, for a scene whose backing GPU resources
/// are about to be (or have just been) freed: after an AssetCache::Clear, a
/// scene that is not re-resolved holds pointers into released memory. A scene
/// that is still resident but not being drawn — the editor's dormant level while
/// the game has travelled elsewhere — is exactly that case, and it is cheaper
/// and safer to drop its pointers than to keep its assets alive. It re-resolves
/// when it comes back into use.
void ClearSceneAssetBindings(ECS::Scene &scene);

} // namespace Assisi::Runtime
