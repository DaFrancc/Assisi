/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file GroundCache.hpp
/// @brief The ground around the camera with its materials already blended, kept
/// from one frame to the next.
///
/// Blending two materials takes a dozen texture reads and the search for which
/// they are, for every pixel of ground in every frame, though the answer never
/// changes. Here it is worked out once for each texel of the levels
/// GroundCacheGrid keeps, and a pixel reads that. The levels are compressed as
/// they are painted, to a quarter of the memory, which also makes them quicker
/// to read.

#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/GroundCacheGrid.hpp>
#include <Assisi/Render/Material.hpp>

#include <nvrhi/nvrhi.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Assisi::Render
{

/// @brief terrain_cache.comp's CacheConstants, field for field.
struct GroundCacheConstants
{
    glm::ivec2 low{0};
    glm::vec2 textureLow{0.0f};
    glm::vec2 placeLow{0.0f};
    float metresPerTexel = 0.0f;
    float repeats = 0.0f;
    float pointsPerMetre = 0.0f;
    uint32_t firstRow = 0u;
};

/// @brief terrain/surface.glsl's CacheLevel, field for field.
struct GroundCacheLevel
{
    glm::vec4 texturing{0.0f};
    glm::vec4 painted{0.0f};
};

/// @brief The most @p material's roughness is widened by to steady its glints.
[[nodiscard]] float SpecularAntiAliasingOf(const MaterialConstants &material);

/// @brief Whether kept ground stores all there is to @p material: it does not
/// glow, tint its shine or scatter light as rough clay does.
[[nodiscard]] bool IsKeepable(const MaterialConstants &material);

class GroundCache
{
  public:
    struct InitParams
    {
        nvrhi::IDevice *device = nullptr;
        /// The asset cache's material textures, and its table of materials.
        nvrhi::IBindingLayout *bindlessLayout = nullptr;
        nvrhi::IDescriptorTable *bindlessTable = nullptr;
        nvrhi::IBuffer *materialTable = nullptr;
        /// CreateGroundNoise's.
        nvrhi::ITexture *noise = nullptr;
        std::string spvPath;
    };

    /// @brief The ground that is kept, and what it is painted from.
    struct Source
    {
        /// The Geometry::GroundMap's texture.
        nvrhi::ITexture *points = nullptr;
        /// Each material's row in the material table, and where this ground's
        /// start.
        nvrhi::IBuffer *rows = nullptr;
        /// From the ground's north-west corner to the camera, in metres.
        glm::dvec2 camera{0.0};
        /// Changes whenever what is painted would.
        uint64_t version = 0u;
        /// Metres the materials' textures cover before they repeat.
        double textureSize = 1.0;
        /// Ground points a metre, or zero where one material covers all of it.
        float pointsPerMetre = 0.0f;
        uint32_t firstRow = 0u;
    };

    [[nodiscard]] bool Initialize(const InitParams &params);

    /// @brief Paints what the camera's moving brought into reach, or some of it.
    /// False if ground cannot be kept.
    [[nodiscard]] bool Update(nvrhi::ICommandList *commandList, const Source &source);

    /// @brief Frees the textures.
    void Release();

    /// @brief Each level's colour and roughness, or null before Update.
    [[nodiscard]] nvrhi::ITexture *Color() const { return _color; }
    /// @brief Each level's bumps, occlusion and metal.
    [[nodiscard]] nvrhi::ITexture *Bumps() const { return _bumps; }

    /// @brief Whether all the ground within the levels' reach is painted.
    [[nodiscard]] bool Whole() const { return _grid.Whole(); }

    /// @brief What the shader reads the levels with, as of the last Update.
    [[nodiscard]] std::array<GroundCacheLevel, kGroundCacheLevels> Levels() const;

  private:
    [[nodiscard]] bool CreateTextures();
    void Paint(nvrhi::ICommandList *commandList, nvrhi::IBindingSet *bindings, const GroundPainting &painting) const;

    nvrhi::IDevice *_device = nullptr;
    nvrhi::IDescriptorTable *_bindlessTable = nullptr;
    nvrhi::IBuffer *_materialTable = nullptr;
    nvrhi::ITexture *_noise = nullptr;
    nvrhi::BindingLayoutHandle _layout;
    nvrhi::ComputePipelineHandle _pipeline;
    nvrhi::SamplerHandle _sampler;
    nvrhi::TextureHandle _color;
    nvrhi::TextureHandle _bumps;
    /// Where the compressed blocks are written before they are copied to a
    /// level: no shader can write to a compressed texture.
    nvrhi::TextureHandle _colorBlocks;
    nvrhi::TextureHandle _bumpBlocks;
    GroundCacheGrid _grid;
    Source _source;
    std::vector<GroundPainting> _paintings;
    bool _failed = false;
};

} // namespace Assisi::Render
