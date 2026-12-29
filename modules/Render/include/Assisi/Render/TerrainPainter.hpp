/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file TerrainPainter.hpp
/// @brief Paints the picture of a whole ground that is drawn of it far away.
///
/// Up close ground is its materials' own textures, two at a time. Far off a
/// pixel covers metres of it, and one read of a small picture of the average
/// colours says as much, without shimmer or repeats.

#include <Assisi/Render/ComputeShader.hpp>

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <string>

namespace Assisi::Render
{

/// @brief The most texels along a side of a picture: three metres each across
/// six kilometres, for twenty megabytes.
inline constexpr uint32_t kMaxTerrainPictureSize = 2048u;

/// @brief terrain_picture.comp's PictureConstants, field for field.
struct TerrainPictureConstants
{
    uint32_t size = 0u;
    uint32_t firstRow = 0u;
    float metres = 0.0f;
    uint32_t unused = 0u;
};

/// @brief How many texels a picture of ground with @p points points along a
/// side has: one between each two, up to the most.
/// @pre @p points is a power of two and one more.
[[nodiscard]] uint32_t TerrainPictureSize(uint32_t points);

class TerrainPainter
{
  public:
    struct InitParams
    {
        nvrhi::IDevice *device = nullptr;
        /// The asset cache's material textures, and its table of materials.
        nvrhi::IBindingLayout *bindlessLayout = nullptr;
        nvrhi::IDescriptorTable *bindlessTable = nullptr;
        nvrhi::IBuffer *materialTable = nullptr;
        /// CreateGroundNoise's, the one the ground up close is drawn with.
        nvrhi::ITexture *noise = nullptr;
        std::string pictureSpvPath;
        std::string mipSpvPath;
    };

    /// @brief What a picture is painted from.
    struct Source
    {
        /// The Geometry::GroundMap's texture.
        nvrhi::ITexture *points = nullptr;
        /// Each material's row in the material table, and where this ground's
        /// start.
        nvrhi::IBuffer *rows = nullptr;
        uint32_t firstRow = 0u;
        /// Metres along a side of the ground.
        float metres = 0.0f;
    };

    [[nodiscard]] bool Initialize(const InitParams &params);

    /// @brief An unpainted picture of ground with @p points points along a
    /// side, or null.
    [[nodiscard]] nvrhi::TextureHandle CreatePicture(uint32_t points) const;

    /// @brief Paints all of @p picture, and its mips. False if it could not.
    bool Paint(nvrhi::ICommandList *commandList, nvrhi::ITexture *picture, const Source &source) const;

  private:
    nvrhi::IDevice *_device = nullptr;
    nvrhi::IDescriptorTable *_bindlessTable = nullptr;
    nvrhi::IBuffer *_materialTable = nullptr;
    nvrhi::ITexture *_noise = nullptr;
    nvrhi::BindingLayoutHandle _layout;
    nvrhi::ComputePipelineHandle _pipeline;
    nvrhi::SamplerHandle _sampler;
    ComputeShader _mipShader;
};

} // namespace Assisi::Render
