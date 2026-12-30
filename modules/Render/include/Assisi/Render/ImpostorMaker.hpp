/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file ImpostorMaker.hpp
/// @brief Photographs models for their impostors, while the game runs.
///
/// The graphics card draws a model from every side at once, a worker thread
/// turns the photos into textures, and the AssetCache keeps the result. One
/// model at a time, over a few frames; until one is done its copies are drawn
/// as the mesh they are.

#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/Render/Impostor.hpp>
#include <Assisi/Render/ImpostorSettings.hpp>

#include <nvrhi/nvrhi.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Assisi::Render
{
class AssetCache;

class ImpostorMaker
{
  public:
    struct InitParams
    {
        nvrhi::IDevice *device = nullptr;
        Core::JobSystem *jobs = nullptr;
        /// The AssetCache's, which must outlive this.
        nvrhi::IBindingLayout *bindlessLayout = nullptr;
        nvrhi::IDescriptorTable *bindlessTable = nullptr;
        nvrhi::IBuffer *materialTable = nullptr;
        std::string photoVertexSpvPath;
        std::string photoPixelSpvPath;
        std::string shrinkSpvPath;
    };

    /// @return false when a shader failed to load, which leaves every copy drawn
    ///         as its mesh.
    [[nodiscard]] bool Initialize(const InitParams &params);
    [[nodiscard]] bool IsValid() const { return _shrinkPipeline != nullptr; }

    /// @brief How sharp to take photos. Impostors that differ are made again.
    void Configure(const ImpostorSettings &settings) { _settings = Sanitized(settings); }
    [[nodiscard]] const ImpostorSettings &Settings() const { return _settings; }

    /// @brief Whether a model that was asked for has no photos of itself yet, as
    /// of the last Update.
    [[nodiscard]] bool IsBusy() const { return _work.has_value(); }

    /// @brief The impostor of @p mesh drawn with @p materials, one for each of
    /// its slots, or null while there is none. Asking is what has one made, and
    /// a model has to be asked for every frame until it is.
    ///
    /// After a material or the settings change, the old one is returned until its replacement
    /// is made.
    const Impostor *Resolve(const AssetCache &cache, const MeshBuffer &mesh,
                            std::span<const Material *const> materials);

    /// @brief Moves the work on: keeps what has been finished, and starts on the
    /// next model asked for since the last call. Once a frame, after the frame's
    /// last Resolve.
    void Update(AssetCache &cache);

  private:
    /// A model asked for. The mesh and materials are the AssetCache's and may be
    /// gone in the next frame.
    struct Request
    {
        ImpostorSubject subject;
        const MeshBuffer *mesh = nullptr;
        std::vector<const Material *> materials;
    };

    /// The model being made, and everything of it that is needed at the end.
    struct Work
    {
        ImpostorSubject subject;
        std::vector<MaterialConstants> taken;
        /// What the card's material is copied from.
        Geometry::MaterialData look;
        Geometry::BoundingSphere bounds;
        Geometry::Aabb box;
        nvrhi::StagingTextureHandle color;
        nvrhi::StagingTextureHandle shape;
        nvrhi::EventQueryHandle photographed;
        uint32_t photoSize = 0u;
        /// Valid once the photos have been handed to a worker.
        Core::Task<std::optional<ImpostorPhotos>> finishing;
    };

    /// What a photo is taken on, and the textures they are gathered in. Kept
    /// only while there are models to photograph.
    struct Studio
    {
        nvrhi::TextureHandle color;
        nvrhi::TextureHandle shape;
        nvrhi::TextureHandle depth;
        nvrhi::FramebufferHandle framebuffer;
        nvrhi::TextureHandle keptColor;
        nvrhi::TextureHandle keptShape;
        nvrhi::BindingSetHandle shrinkBindings;
        uint32_t photoSize = 0u;
    };

    [[nodiscard]] bool CreatePipelines(const InitParams &params);
    [[nodiscard]] bool OpenStudio();
    void Photograph(const Request &request);
    void TakePhoto(nvrhi::ICommandList *commandList, const Request &request, glm::uvec2 view) const;
    /// Hands the photos to a worker once the graphics card is done with them.
    void Develop(Image::PixelFormat format);
    /// Gives the finished impostor to @p cache, if it is still asked for.
    void Keep(AssetCache &cache);
    [[nodiscard]] bool IsRefused(const ImpostorSubject &subject) const;

    nvrhi::IDevice *_device = nullptr;
    Core::JobSystem *_jobs = nullptr;
    nvrhi::DescriptorTableHandle _bindlessTable;

    nvrhi::FramebufferInfo _studioInfo;
    nvrhi::BindingSetHandle _photoBindings;
    /// By whether the back of a triangle shows.
    std::array<nvrhi::GraphicsPipelineHandle, 2> _photoPipelines;
    nvrhi::BindingLayoutHandle _shrinkLayout;
    nvrhi::ComputePipelineHandle _shrinkPipeline;

    ImpostorSettings _settings;
    Studio _studio;
    std::optional<Work> _work;
    std::vector<Request> _requests;
    /// What could not be made, so it is not tried again every frame.
    std::vector<ImpostorSubject> _refused;
};

} // namespace Assisi::Render
