/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file PlacedMeshRenderer.hpp
/// @brief Draws placement lists: holds their copies on the graphics card and has
/// placed_cull.comp pick what each view draws.
///
/// The copies are sent once. A frame sends which squares of them its views
/// reach, and a copy that was hidden or shown; the shader does the rest.

#include <Assisi/Render/Buffer.hpp>
#include <Assisi/Render/ComputeShader.hpp>
#include <Assisi/Render/IndirectDrawInputs.hpp>
#include <Assisi/Render/PlacedMeshes.hpp>
#include <Assisi/Render/ShadowDepthRenderer.hpp>

#include <nvrhi/nvrhi.h>

#include <cstdint>
#include <span>
#include <vector>

namespace Assisi::Render
{

class PlacedMeshRenderer;

/// @brief The placement lists that shade a frame's shadow maps, and what draws
/// them.
struct PlacedShadowCaster
{
    PlacedMeshRenderer &renderer;
    const PlacedFrame &frame;
    /// What the shadow maps' views are measured from, in the world.
    glm::dvec3 origin{0.0};
};

class PlacedMeshRenderer
{
  public:
    /// @brief What a frame's lists changed about the ones before.
    struct Change
    {
        /// The copies hidden or shown. Valid until the next Prepare.
        std::span<const PlacedToggle> toggled;
        /// Whether the lists or their models are different ones.
        bool rebuilt = false;
    };

    /// @return false when the shader failed to load, which leaves placement
    ///         lists undrawn.
    [[nodiscard]] bool Initialize(nvrhi::IDevice *device);
    [[nodiscard]] bool IsValid() const { return _shader.IsValid(); }

    /// @brief Bring the graphics card's copies up to date with @p frame. Before
    /// anything of the frame is drawn.
    Change Prepare(nvrhi::ICommandList *commandList, const PlacedFrame &frame);

    [[nodiscard]] const PlacedTables &Tables() const { return _tables; }

    /// @brief Pick what the camera sees. @p frustum is measured from the
    /// frame's eye.
    void CullForCamera(nvrhi::ICommandList *commandList, const PlacedFrame &frame, const Frustum &frustum);

    /// @brief What the last CullForCamera kept, for MeshPass::SubmitPlaced.
    [[nodiscard]] const IndirectDrawInputs &CameraDraws() const { return _camera.draws; }

    /// @brief Draw the copies that cast shadows into @p targets, which @p
    /// depthRenderer draws the other casters into.
    void DrawShadows(nvrhi::ICommandList *commandList, const ShadowDepthRenderer &depthRenderer,
                     const ShadowPipelines &pipelines, std::span<const ShadowDepthTarget> targets,
                     const PlacedShadowCaster &caster);

  private:
    /// The buffers one set of views is culled through. The camera's are its own
    /// because the lit pass draws from them after the shadows have used theirs.
    struct Work
    {
        PlacedPlan plan;
        IndirectDrawInputs draws;
        Buffer views;
        Buffer runs;
        Buffer instances;
        nvrhi::BufferHandle commands;
        nvrhi::BindingSetHandle bindings;
        uint32_t commandCapacity = 0u;
    };

    void Upload(nvrhi::ICommandList *commandList);
    void Cull(nvrhi::ICommandList *commandList, const PlacedFrame &frame, std::span<const PlacedView> views,
              Work &work);
    /// Makes @p work's buffers large enough for its plan.
    void Reserve(Work &work);
    void Bind(Work &work);
    /// The arena's buffers, which every model of @p frame is in.
    static void FindGeometry(const PlacedFrame &frame, IndirectDrawInputs &draws);

    nvrhi::IDevice *_device = nullptr;
    ComputeShader _shader;
    PlacedTables _tables;

    // The tables, sent when they are built.
    Buffer _placements;
    Buffer _kinds;
    Buffer _levels;
    Buffer _batches;

    Work _camera;
    Work _shadows;
    std::vector<PlacedView> _shadowViews;
};

} // namespace Assisi::Render
