/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file MeshPass.hpp
/// @brief NVRHI graphics pipeline for drawing lit, opaque scene geometry.
///
/// One pipeline and one binding set shared by every entity (stage D):
/// `MeshBuffer`'s vertex layout in, per-object data (world matrix + material id)
/// read from a per-instance structured buffer indexed by gl_InstanceIndex, a
/// per-frame constant buffer carrying the camera / view-projection / cluster-grid
/// parameters, the material's glTF metallic-roughness factors fetched from the
/// AssetCache's material table (and its textures from the bindless table) by that
/// id, and clustered point/spot/directional lighting (see ClusterGrid) read
/// directly from mesh.frag. Nothing binds per-draw — the whole span draws
/// against one binding set + the bindless table as instanced indirect commands,
/// built either on the CPU (Submit) or by a MeshCuller (SubmitIndirect).

#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <nvrhi/nvrhi.h>

#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Buffer.hpp>
#include <Assisi/Render/ClusterGrid.hpp>
#include <Assisi/Render/Clouds.hpp>
#include <Assisi/Render/DrawItem.hpp>
#include <Assisi/Render/Fog.hpp>
#include <Assisi/Render/FogVolumeBuffers.hpp>
#include <Assisi/Render/IndirectDrawInputs.hpp>
#include <Assisi/Render/IndirectLighting.hpp>
#include <Assisi/Render/Material.hpp>
#include <Assisi/Render/MeshBuffer.hpp>
#include <Assisi/Render/RenderFrame.hpp>
#include <Assisi/Render/SceneDepth.hpp>
#include <Assisi/Render/ShadowCascades.hpp>
#include <Assisi/Render/ShadowSettings.hpp>

namespace Assisi::Core
{
class TaskGroup;
} // namespace Assisi::Core

namespace Assisi::Render
{
/// @brief Which material channel the mesh pass visualizes instead of the lit
/// result. None = the normal render; the rest short-circuit the shader to one
/// channel for debugging. Values must match the `kDebug*` constants in
/// mesh.frag (packed into FrameConstants).
enum class MaterialDebugView : uint32_t
{
    None = 0,
    BaseColor,
    Metallic,
    Roughness,
    Normal,
    Occlusion,
    Emissive,
    /// What screen-space occlusion left open at each pixel; white on a frame it
    /// did not run.
    ScreenOcclusion,
    /// How far each pixel's smoothed normal bends from its flat triangle: green
    /// unbent, yellow toward the import check's limit, red past it, where the
    /// mesh is smoothed over a corner too sharp for its shadows. Grey for a
    /// material whose shadows do not follow its smoothing.
    Smoothing,
};

/// @brief Which of the mesh pass's two pipeline sets a draw goes through.
///
/// The prepass writes the scene's depth, and cuts masked materials' holes; the
/// lit pass after it shades exactly the surfaces the prepass kept and writes no
/// depth of its own.
enum class MeshPassStage : uint8_t
{
    DepthPrepass,
    Lit,
    Count_
};

/// @brief The depth test the lit pass draws @p pipeline's surfaces with over the
/// depth prepass. Its shader never alpha-tests there: the prepass already did.
///
/// A cutout passes only where its depth equals the stored depth, which is where
/// the prepass kept it; a hole lies nearer than whatever shows through it and
/// fails, instead of being shaded and thrown away. Solid surfaces keep nearer or
/// same, which gives them the same pixels, because equal can weaken coarse depth
/// rejection on some hardware.
[[nodiscard]] inline constexpr nvrhi::ComparisonFunc AfterPrepassDepthTest(MeshPipeline pipeline)
{
    return MeshPipelineIsMasked(pipeline) ? kSceneDepthSame : kSceneDepthNearerOrSame;
}

/// @brief Which faces of a see-through surface one blended draw rasterizes.
///
/// A double-sided see-through surface is drawn twice, its back faces and then
/// its front faces over them: through a closed shell such as a glass box, the
/// far side is seen behind the near one. A single-sided surface is drawn once,
/// front faces only.
enum class BlendedFaces : uint8_t
{
    Back,
    Front,
    Count_
};

/// @brief One instanced draw of the blended pass: @ref instanceCount records
/// from @ref firstInstance, all of one submesh, through @ref faces' pipeline.
struct BlendedDraw
{
    const MeshBuffer *mesh = nullptr;
    uint32_t submeshIndex = 0;
    uint32_t firstInstance = 0;
    uint32_t instanceCount = 0;
    BlendedFaces faces = BlendedFaces::Front;
};

/// @brief The draws that composite @p items, which are sorted farthest first,
/// in the order they must be recorded. Item i's instance record is record i.
///
/// Neighbouring single-sided items of the same submesh share one instanced
/// draw, which rasterizes its instances in order. A double-sided item is never
/// merged: its two draws must both land before the nearer item's.
/// @pre Every item has a mesh and a blended material.
void PlanBlendedDraws(std::span<const DrawItem> items, std::vector<BlendedDraw> &out);

/// @brief What the shadow lookup draws instead of shading, for diagnosis.
///
/// Wire encoding: the shader switches on the integer. Separate from
/// MaterialDebugView because these describe the lookup rather than the surface,
/// and because two of them have to run the lookup to have anything to report.
enum class ShadowDebugView : uint32_t
{
    None = 0,
    /// Tint the lit result by which cascade each pixel sampled — the view that
    /// makes a split distance or a blend band visible.
    Cascades,
    /// The distance, in metres, between the fragment and the occluder the map
    /// recorded at its own lookup: red where one sits nearer the light (which is
    /// what shadow looks like), green where nothing does, blue where the lookup
    /// left the cascade. Reads the centre texel unfiltered, because a filtered
    /// tap returns a fraction and a fraction cannot distinguish the map holding
    /// the wrong occluder from it holding the right one at the wrong depth.
    Margin,
    /// The visibility that shades the pixel, against the two narrower answers
    /// inside it: red is what SunVisibility returns, green this cascade's own
    /// filtered lookup, blue its centre tap. Black and white are the two correct
    /// cases; red alone is the blend relighting what its cascade shadowed, and
    /// yellow is the kernel finding light its centre did not. Every stage that
    /// can add light is on screen at once, so a leak names its own stage.
    Taps,
    Count_,
};

class MeshPass
{
public:
    MeshPass() = default;

    /// @brief Inputs to Initialize(). Grouped into a struct so the call site
    /// stays legible and adding an input doesn't ripple through every caller.
    struct InitParams
    {
        nvrhi::IDevice *device = nullptr;
        /// Compiled-SPIR-V shader paths (see ShaderModule.hpp).
        /// The see-through pass's vertex stage, and the lit pixel shader.
        std::string vertexShaderSpvPath;
        std::string pixelShaderSpvPath;
        /// The same pixel shader built for see-through surfaces: diffuse light
        /// and glow faded by alpha, written for premultiplied blending.
        std::string blendedPixelShaderSpvPath;
        /// The depth prepass's builds: the vertex stage alone, the same with the
        /// varyings the alpha test reads, and that test.
        std::string depthVertexShaderSpvPath;
        std::string maskedDepthVertexShaderSpvPath;
        std::string maskedDepthPixelShaderSpvPath;
        /// The lit pass's vertex stage, with a position invariant so its depth
        /// matches the prepass's to the bit — see mesh.vert.
        std::string invariantVertexShaderSpvPath;
        /// An impostor's card in the prepass and lit.
        std::string impostorDepthVertexShaderSpvPath;
        std::string impostorDepthPixelShaderSpvPath;
        std::string impostorVertexShaderSpvPath;
        std::string impostorPixelShaderSpvPath;
        /// Must outlive the pass — its light buffers bind into every binding set.
        const ClusterGrid *clusterGrid = nullptr;
        /// Must outlive the pass — its buffers bind into every binding set.
        const FogVolumeBuffers *fogVolumes = nullptr;
        /// The AssetCache's bindless material-texture table + layout (stage D):
        /// the layout joins the pipeline as register space 1, the table binds
        /// every draw. Both must outlive the pass (AssetCache owns them; the
        /// handles stay stable across Clear()).
        nvrhi::IBindingLayout *bindlessLayout = nullptr;
        nvrhi::IDescriptorTable *bindlessTable = nullptr;
        /// The AssetCache's material table (stage D): a structured buffer whose
        /// row `Material::Id()` holds that material's constants. Bound into the
        /// pass's one binding set; the shader fetches a row per instance. Fixed
        /// capacity, so the handle is stable across Clear(). Must outlive the pass.
        nvrhi::IBuffer *materialTable = nullptr;
    };

    /// @brief Loads the shaders and creates everything but the pipelines, which
    /// RebuildPipelines builds.
    /// @return false if a shader failed to load or a resource failed to create.
    [[nodiscard]] bool Initialize(const InitParams &params);

    /// @brief Builds the graphics pipelines against @p framebufferInfo, as tasks
    /// of @p tasks: they are what a first launch spends most of its time on.
    /// Again when the render target's sample count changes at runtime (see
    /// Render::PostProcess): a pipeline built for sampleCount=1 isn't compatible
    /// with an MSAA framebuffer. Existing binding sets (which don't depend on
    /// FramebufferInfo) stay valid and cached.
    ///
    /// Once @p tasks has been waited for, IsValid() says whether all were built;
    /// one that was not is logged.
    /// @pre Initialize() returned true.
    void RebuildPipelines(const nvrhi::FramebufferInfo &framebufferInfo, Core::TaskGroup &tasks);

    /// @brief What the mesh shader needs to sample the sun's cascades.
    ///
    /// A null @ref fit — or one whose count is zero — means no shadowing sun
    /// this frame, and the shader skips the lookup on a frame constant rather
    /// than sampling a map that holds nothing. The sun and the local lights are
    /// independent halves: a scene may have a shadowed sun and no shadowed
    /// lamp, or the reverse.
    struct SunShadowFrame
    {
        /// This frame's fitted cascades. Not retained past the call.
        const CascadeFit *fit = nullptr;
        /// The knobs the fit was made with; the filter, blend band and biases
        /// ride into the shader from here.
        SunShadowSettings settings;
        /// Where the lit pass's origin, the camera, is in the frame the cascades
        /// were fitted in. Each cascade's matrix is handed to the shader moved by
        /// it, so a position the lit pass measures from the camera finds its
        /// texel.
        glm::vec3 sampledFrom{0.f};
        /// Which directional light the cascades belong to, as an index into the
        /// buffer the shader reads. Only that light's radiance is shadowed.
        uint32_t sunLightIndex = 0;
        /// Whether the lookup sizes its kernel from a blocker search, as
        /// PcssShadesSun resolves it, so the pass never re-derives which setting
        /// names which half.
        bool pcss = false;
    };

    /// @brief What the mesh shader needs to sample the local-light atlas.
    struct LocalShadowFrame
    {
        /// The knobs the atlas was drawn with. Only the filter reaches the
        /// shader from here — every bias is per tile, because a demoted tile is
        /// biased differently from a full-size one, and rides in the view table.
        LocalShadowSettings settings;
        /// Whether any local light holds an atlas tile this frame. False leaves
        /// both light loops taking no lookup at all, which is what a scene with
        /// no shadowed lamp in it pays.
        bool active = false;
        /// As SunShadowFrame::pcss, resolved by PcssShadesLocals.
        bool pcss = false;
    };

    /// @brief Everything the per-frame constant buffer carries. Grouped so the
    /// call site names what it sets rather than counting a dozen arguments.
    struct FrameConstantsParams
    {
        glm::mat4 viewProjection{1.f};
        glm::mat4 view{1.f};
        uint32_t screenWidth = 0;
        uint32_t screenHeight = 0;
        float nearZ = 0.f;
        float farZ = 0.f;
        uint32_t dirLightCount = 0;
        MaterialDebugView debugView = MaterialDebugView::None;
        /// Which diagnostic overlay the shadow lookups draw, if any.
        ShadowDebugView shadowDebugView = ShadowDebugView::None;
        /// What reaches a surface from everything that is not a light, as the
        /// frame's indirect-lighting provider answered it. The pass carries the
        /// answer and never asks which provider gave it.
        IndirectConstants indirect;
        SunShadowFrame sunShadows;
        LocalShadowFrame localShadows;
        /// The level's fog, already resolved against its sky. A default one is
        /// off, and the shader takes none of it.
        FogConstants fog;
        /// The placed fog volumes' lanes, FogVolumeFrame::Lanes. Zero draws none.
        glm::uvec4 fogVolumes{0u};
        /// Whether SetAmbientOcclusion's texture holds this frame's screen-space
        /// occlusion. False leaves the shader reading no texture and taking the
        /// indirect expressions it had before there was any.
        bool screenOcclusion = false;
        /// The wind SetWindData's models move in.
        SwayConstants sway;
        /// Where SetCloudShadow's map lies. A default one casts nothing, and the
        /// shader reads no map.
        CloudShadowConstants cloudShadow;
    };

    /// @brief Updates the per-frame constant buffer (view-projection + camera view
    /// matrix + cluster-grid parameters + the sun's cascades). Call once per
    /// frame, before Submit. The vertex shader multiplies the view-projection by
    /// each instance's world matrix for clip position, so the model matrix never
    /// leaves the GPU.
    void UpdateFrameConstants(nvrhi::ICommandList *commandList, const FrameConstantsParams &params) const;

    /// @brief Point the shader at the sun's cascade array (ShadowPass owns it),
    /// or at none.
    ///
    /// Null binds a one-texel placeholder, because a binding set may not have
    /// a hole in it; the shader reads the cascades only on a frame whose
    /// constants say they hold something. A different handle invalidates the
    /// cached set, which is what a resolution or cascade-count change produces.
    void SetShadowMap(nvrhi::ITexture *cascades);

    /// @brief Point the shader at the local-light atlas (LocalShadowPass owns
    /// it), or at none, on the same terms as the cascade array above.
    void SetShadowAtlas(nvrhi::ITexture *atlas);

    /// @brief Point the shader at the frame's shadow view table
    /// (ShadowDepthRenderer owns it).
    ///
    /// Null before anything has drawn a shadow map, which is the state a scene
    /// with no shadows in it stays in: the pass binds a one-row empty table in
    /// its place, because a binding set may not have a hole in it. The table
    /// grows, and a growth swaps the handle, which invalidates the cached set.
    void SetShadowViewTable(nvrhi::IBuffer *views);

    /// @brief Point the shader at the sky probe's prefiltered cube (SkyProbe
    /// owns it), or at none.
    ///
    /// Null binds an empty placeholder, which is what a scene with no probe
    /// draws with. It is never sampled: the shader only reads the environment
    /// while the frame constants say one answers, and the provider that says
    /// so is the one that set this. A different handle invalidates the cached
    /// set.
    void SetEnvironment(nvrhi::ITexture *specularCube);

    /// @brief Point the shader at screen-space occlusion's result (SsaoPass
    /// owns it), or at none.
    ///
    /// Null binds a placeholder, on the same terms as the environment's: the
    /// shader reads the texture only on a frame whose constants say occlusion
    /// ran. A different handle invalidates the cached set.
    void SetAmbientOcclusion(nvrhi::ITexture *occlusion);

    /// @brief Point the shader at the clouds' shadow map (CloudPass owns it), or
    /// at none, on the same terms as occlusion: the shader reads it only on a
    /// frame whose constants say clouds cast.
    void SetCloudShadow(nvrhi::ITexture *shadow);

    /// @brief Point the vertex shader at how each vertex moves in the wind
    /// (GeometryArena::WindBuffer), or at none. It is read only for an instance
    /// whose InstanceSway says it moves.
    void SetWindData(nvrhi::IBuffer *wind);

    /// @brief Submission counts from one Submit — the consumer half of the
    /// draw-stats (the producer counts drawn/culled). They describe the batching
    /// the frame collapsed to: @p instances is the per-instance records uploaded
    /// (== DrawItems drawn); @p batches is the instanced draw commands after
    /// coalescing consecutive same-(mesh,submesh) items (the count that drops as
    /// the scene instances better — see the "Sort Draws" A/B); @p drawCalls is the
    /// `drawIndexedIndirect` API calls issued (one per arena buffer-group, so ~1
    /// while everything shares the one GeometryArena from stage C).
    struct SubmitStats
    {
        uint32_t instances = 0;
        uint32_t batches   = 0;
        uint32_t drawCalls = 0;
    };

    /// @brief One per-object record: uploaded into the instance buffer each frame
    /// and indexed in the vertex shader by gl_InstanceIndex (each draw sets its
    /// startInstanceLocation). Mirrors mesh.vert's `InstanceData` std430
    /// struct — mat4 (0..63) + uint (64), padded to the 16-byte array stride
    /// std430 gives the struct.
    ///
    /// Lives here rather than in the .cpp only so the pass can keep a reusable
    /// scratch vector of these across frames; it is not part of the caller-facing
    /// API and no other translation unit builds one.
    struct InstanceData
    {
        glm::mat4 model;
        uint32_t materialIndex;  // row into the material table (== Material::Id()).
        /// What mesh/fade.glsl reads; 0 for one drawn at a single detail level.
        float fade = 0.f;
        InstanceSway sway{};
    };
    static_assert(sizeof(InstanceData) == 80, "InstanceData must match the shader's std430 array stride.");

    /// @brief Records `items` into `frame` as CPU-built indirect draws (stage E).
    /// Uploads all per-object data (world matrix + material id) into the instance
    /// buffer first — one contiguous record per item, indexed in the shader by
    /// gl_InstanceIndex — then coalesces consecutive items that share geometry
    /// (same mesh + submesh) into instanced `DrawIndexedIndirectArguments`: a run
    /// of N such items becomes one command with instanceCount = N and
    /// startInstanceLocation at the run's first record. Because the material id is
    /// per-instance (read from that record), a batch may mix materials — only the
    /// geometry range must match. The command buffer is multi-drawn with one
    /// `drawIndexedIndirect` per arena buffer-group (~1, since stage C shares one
    /// GeometryArena). The caller sorts the span by DrawItem::sortKey
    /// (material/mesh-major): that ordering places identical same-material meshes
    /// adjacent, so they coalesce — the sort drives instancing, not binds.
    /// Items must reference live resources (valid until the frame is submitted).
    /// @param frame  The frame's command list + framebuffer + viewport size.
    /// @param stage  Which pipeline set records the draws. A DepthPrepass
    ///               submission is kept, and Redraw replays it lit.
    /// @pre IsValid() — call Initialize() first, and UpdateFrameConstants() this frame.
    [[nodiscard]] SubmitStats Submit(const RenderFrame &frame, std::span<const DrawItem> items,
                                     MeshPassStage stage) const;

    /// @brief Draws a GPU-culled frame: binds the global set against @p in's
    /// instance buffer, points the pipeline at the cull pass's batch-command
    /// buffer, and issues one `drawIndexedIndirect` per pipeline half (empty
    /// batches draw 0 instances). Reports the API calls in `drawCalls`; the caller
    /// reports the survivor/batch tallies from the culler.
    /// @pre IsValid(), UpdateFrameConstants() this frame, and a MeshCuller::Cull
    ///      recorded into the same command list ahead of this call.
    [[nodiscard]] SubmitStats SubmitIndirect(const RenderFrame &frame, const IndirectDrawInputs &in,
                                             MeshPassStage stage) const;

    /// @brief Draws @p in the same way, beside the frame's own submission: Redraw
    /// does not repeat it.
    /// @pre As SubmitIndirect, with whatever filled @p in recorded ahead.
    [[nodiscard]] SubmitStats SubmitPlaced(const RenderFrame &frame, const IndirectDrawInputs &in,
                                           MeshPassStage stage) const;

    /// @brief Record this frame's last Submit or SubmitIndirect again, through
    /// @p stage's pipelines.
    ///
    /// What the lit pass after a prepass draws with: the same instance records
    /// and indirect commands, already uploaded, so both passes draw the very same
    /// list and nothing is extracted, sorted, culled or uploaded twice.
    /// Draws nothing when nothing has been submitted since UpdateFrameConstants.
    [[nodiscard]] SubmitStats Redraw(const RenderFrame &frame, MeshPassStage stage) const;

    /// @brief Draws see-through surfaces over the finished opaque scene and sky.
    ///
    /// Each blends over what is behind it and writes no depth, so @p items must
    /// arrive farthest first (MakeBlendedSortKey, sorted stably). They are drawn
    /// in that order (PlanBlendedDraws), from records and commands of their own,
    /// which leaves this frame's opaque submission for Redraw untouched.
    /// @pre IsValid(), UpdateFrameConstants() this frame; every item has a mesh
    ///      and a blended material.
    [[nodiscard]] SubmitStats SubmitBlended(const RenderFrame &frame, std::span<const DrawItem> items) const;

    bool IsValid() const
    {
        for (const StagePipelines &stage : _pipelines)
        {
            for (const nvrhi::GraphicsPipelineHandle &pipeline : stage)
            {
                if (pipeline == nullptr)
                {
                    return false;
                }
            }
        }
        for (const nvrhi::GraphicsPipelineHandle &pipeline : _impostorPipelines)
        {
            if (pipeline == nullptr)
            {
                return false;
            }
        }
        for (const nvrhi::GraphicsPipelineHandle &pipeline : _blendedPipelines)
        {
            if (pipeline == nullptr)
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Drops the cached global binding set so the next Submit rebuilds it.
    /// Called on level unload (SceneRenderer::InvalidateAssetBindings). Every handle
    /// the set references survives an AssetCache::Clear (frame CB, sampler, light
    /// buffers, material table, instance buffer), so the rebuild is identical today
    /// — the seam is here for when a referenced resource is recreated.
    void InvalidateBindingSets()
    {
        _globalBindingSet.set = nullptr;
        _placedBindingSet.set = nullptr;
        _blendedBindingSet.set = nullptr;
        _frameBindingSet.set = nullptr;
    }

    /// @brief The layout of the pass's set 0: the frame's constants, lights,
    /// shadows, sky and fog. A pipeline that lights a surface as this pass does,
    /// such as water's, puts it first among its own.
    [[nodiscard]] nvrhi::IBindingLayout *FrameBindingLayout() const { return _bindingLayout; }

    /// @brief This frame's set 0 for such a pipeline. Its instance slot holds a
    /// one-row stand-in: the pipeline brings its own instances.
    /// @pre UpdateFrameConstants() this frame.
    [[nodiscard]] nvrhi::IBindingSet *FrameBindingSet() const
    {
        return GetOrCreateGlobalBindingSet(_frameBindingSet, _noShadowViews.NativeBuffer());
    }

private:
    /// @brief A cached binding set and every non-owned handle it was built
    /// against; a mismatch in any of them means it must be rebuilt.
    struct CachedBindingSet
    {
        nvrhi::BindingSetHandle set;
        const nvrhi::IBuffer *instanceBuffer = nullptr;
        const nvrhi::ITexture *shadowMap = nullptr;
        const nvrhi::ITexture *shadowAtlas = nullptr;
        const nvrhi::IBuffer *shadowViewTable = nullptr;
        const nvrhi::ITexture *environmentCube = nullptr;
        const nvrhi::ITexture *ambientOcclusion = nullptr;
        const nvrhi::ITexture *cloudShadow = nullptr;
        const nvrhi::IBuffer *windData = nullptr;
    };

    /// @brief Builds (once, then caches in @p cache) the pass's binding set:
    /// frame constants, the shared sampler, the clustered-light buffers, the
    /// material table, the per-instance buffer at t6 — @p instanceBuffer, which
    /// is the pass's own (CPU path, blended pass) or the MeshCuller's (GPU path)
    /// — and the shadow maps. Rebuilt when a handle changes (a growth, a switch
    /// between paths, a cascade reallocation) or after InvalidateBindingSets().
    /// The opaque and blended draws keep a cache each, because on the GPU path
    /// they read different instance buffers every frame.
    nvrhi::IBindingSet *GetOrCreateGlobalBindingSet(CachedBindingSet &cache, nvrhi::IBuffer *instanceBuffer) const;

    /// @brief Ensures @p buffer holds at least @p commandCount
    /// DrawIndexedIndirectArguments, reallocating with geometric growth when not.
    /// Unlike the instance buffer this handle is never referenced by a binding set
    /// (it binds via GraphicsState::indirectParams), so a growth needs no set rebuild.
    void EnsureIndirectCapacity(nvrhi::BufferHandle &buffer, uint32_t &capacity, uint32_t commandCount,
                                const char *debugName) const;

    /// @brief Ensures @p buffer holds at least @p count instance records,
    /// reallocating with geometric growth when not. A growth swaps the handle,
    /// which invalidates the binding set built against it.
    void EnsureInstanceCapacity(Buffer &buffer, uint32_t count, const char *debugName) const;

    /// @brief Build the BRDF table on the CPU and upload it, on a command list
    /// of its own. Once, at Initialize.
    [[nodiscard]] bool CreateBrdfTable();

    /// @brief What every pipeline of this pass starts from.
    [[nodiscard]] nvrhi::GraphicsPipelineDesc SurfacePipelineDesc() const;
    /// @brief The same for one that shades over the prepass, short of its shaders.
    [[nodiscard]] nvrhi::GraphicsPipelineDesc LitPipelineDesc(MeshPipeline pipeline) const;

    /// @brief RebuildPipelines' tasks. Each writes only its own handles, null
    /// for one that failed.
    void BuildDepthPipelines(const nvrhi::FramebufferInfo &framebufferInfo);
    void BuildLitPipelines(const nvrhi::FramebufferInfo &framebufferInfo);
    void BuildImpostorLitPipeline(const nvrhi::FramebufferInfo &framebufferInfo);
    void BuildBlendedPipelines(const nvrhi::FramebufferInfo &framebufferInfo);

    /// @brief The pipeline set @p stage draws through.
    [[nodiscard]] const nvrhi::GraphicsPipelineHandle *PipelinesFor(MeshPassStage stage) const;

    /// @brief @p shader with the scene target's @p samples per pixel fixed in,
    /// which the cutout test in mesh/cutout.glsl reads: so the shader and the
    /// pipeline's alpha-to-coverage are decided from the same framebuffer.
    [[nodiscard]] nvrhi::ShaderHandle SpecializeForSamples(nvrhi::IShader *shader, uint32_t samples) const;

    /// @brief Record the CPU path's prepared commands through @p stage.
    [[nodiscard]] SubmitStats RecordCpuDraws(const RenderFrame &frame, MeshPassStage stage) const;

    /// @brief Record @p in's commands through @p stage, with @p cache holding
    /// the set that binds its instances.
    [[nodiscard]] SubmitStats RecordIndirectDraws(const RenderFrame &frame, const IndirectDrawInputs &in,
                                                  MeshPassStage stage, CachedBindingSet &cache) const;

    nvrhi::IDevice *_device = nullptr;
    const ClusterGrid *_clusterGrid = nullptr;
    const FogVolumeBuffers *_fogVolumes = nullptr;

    /// @brief Pixel-shader builds the lit and see-through draws use. Fewer than
    /// the pipelines, because cull mode is rasterizer state — it needs a
    /// pipeline of its own but not a second shader.
    enum PixelShaderVariant : uint32_t
    {
        kPixelShaderOpaque = 0,
        kPixelShaderBlended = 1,
        kPixelShaderVariantCount,
    };

    nvrhi::ShaderHandle _vertexShader;
    nvrhi::ShaderHandle _pixelShaders[kPixelShaderVariantCount];
    nvrhi::ShaderHandle _depthVertexShader;
    nvrhi::ShaderHandle _maskedDepthVertexShader;
    nvrhi::ShaderHandle _maskedDepthPixelShader;
    nvrhi::ShaderHandle _invariantVertexShader;
    nvrhi::InputLayoutHandle _inputLayout;
    nvrhi::BindingLayoutHandle _bindingLayout;
    nvrhi::SamplerHandle _sampler;
    // Gathers the shadow maps' texels raw: the shader compares each against
    // the receiver's plane and blends the four itself, so even a one-tap lookup
    // comes back filtered rather than as a hard 0 or 1.
    nvrhi::SamplerHandle _shadowSampler;
    // One pipeline per stage and MeshPipeline, differing within a stage only in
    // whether they alpha-test and cull back faces. A draw run selects its own
    // off the sort key.
    using StagePipelines = nvrhi::GraphicsPipelineHandle[kMeshPipelineCount];
    StagePipelines _pipelines[std::to_underlying(MeshPassStage::Count_)];
    // The impostors' cards', one per stage.
    nvrhi::ShaderHandle _impostorDepthVertexShader;
    nvrhi::ShaderHandle _impostorDepthPixelShader;
    nvrhi::ShaderHandle _impostorVertexShader;
    nvrhi::ShaderHandle _impostorPixelShader;
    nvrhi::GraphicsPipelineHandle _impostorPipelines[std::to_underlying(MeshPassStage::Count_)];
    // The blended pass's, one per BlendedFaces, rebuilt with the others.
    nvrhi::GraphicsPipelineHandle _blendedPipelines[std::to_underlying(BlendedFaces::Count_)];

    // Which path this frame's draws were last submitted through, and for the GPU
    // path what it was handed, so Redraw can replay them. The CPU path's own
    // scratch below already holds its commands.
    enum class Submission : uint8_t
    {
        None,
        Cpu,
        Indirect
    };
    mutable Submission _lastSubmission = Submission::None;
    mutable IndirectDrawInputs _lastIndirect;
    nvrhi::BufferHandle _frameConstantsBuffer;

    // The sun's cascade array (ShadowPass owns it), or null for none.
    // Non-owning: a reallocation swaps the handle, which invalidates the cached
    // global set.
    nvrhi::ITexture *_shadowMap = nullptr;
    // Bound in the cascade array's and the atlas's places while there is none:
    // one depth texel each, never sampled, because the shader reads a map only
    // on a frame whose constants say it holds something.
    nvrhi::TextureHandle _noShadowCascades;
    nvrhi::TextureHandle _noShadowAtlas;

    // The AssetCache's bindless material-texture table + its layout, and its
    // material table (stage D). Non-owning: the AssetCache owns them and keeps the
    // handles stable across Clear(). The bindless layout is register space 1 in
    // the pipeline; the table is bound as the second binding set each draw. The
    // material table binds into the global binding set (set 0).
    nvrhi::BindingLayoutHandle _bindlessLayout;
    nvrhi::DescriptorTableHandle _bindlessTable;
    nvrhi::IBuffer *_materialTable = nullptr;

    // Per-instance data (world matrix + material id), rebuilt and uploaded each
    // frame from the sorted DrawItems; the vertex shader indexes it by
    // gl_InstanceIndex (= each draw's startInstanceLocation). Grown geometrically
    // when a frame has more items than it holds — a growth swaps the buffer handle,
    // which invalidates _globalBindingSet (see GetOrCreateGlobalBindingSet). Owned
    // by the pass, unlike the AssetCache-owned tables above.
    mutable Buffer _instanceBuffer;
    mutable CachedBindingSet _globalBindingSet;
    mutable CachedBindingSet _placedBindingSet;
    // The blended pass's own records, commands, binding set and scratch, on the
    // same terms as the opaque ones.
    mutable Buffer _blendedInstanceBuffer;
    mutable nvrhi::BufferHandle _blendedIndirectBuffer;
    mutable uint32_t _blendedIndirectCapacity = 0;
    mutable CachedBindingSet _blendedBindingSet;
    // FrameBindingSet's, with no instances behind it.
    mutable CachedBindingSet _frameBindingSet;
    mutable std::vector<InstanceData> _blendedInstances;
    mutable std::vector<BlendedDraw> _blendedDraws;
    mutable std::vector<nvrhi::DrawIndexedIndirectArguments> _blendedCommands;
    // The local-light atlas (LocalShadowPass owns it) and the frame's shadow view
    // table (ShadowDepthRenderer owns it). Non-owning, and both swap handles on a
    // reallocation, which invalidates the cached global set.
    nvrhi::ITexture *_shadowAtlas = nullptr;
    nvrhi::IBuffer *_shadowViewTable = nullptr;
    // Bound in the view table's place while there is no table — which for a
    // scene that shadows nothing is every frame. One row, never read; it exists
    // because a binding set may not have a hole in it. Permanent, not scaffolding.
    Buffer _noShadowViews;

    // The sky probe's environment (SkyProbe owns it), or null for none. The
    // placeholder stands in while there is none, for the same reason the empty
    // view table does.
    nvrhi::ITexture *_environmentCube = nullptr;
    nvrhi::TextureHandle _noEnvironmentCube;
    // Screen-space occlusion's result (SsaoPass owns it), or null for none, and
    // its stand-in on the same terms as the environment's.
    nvrhi::ITexture *_ambientOcclusion = nullptr;
    nvrhi::ITexture *_cloudShadow = nullptr;
    // The arena's, whose handle a growth swaps, or null for none.
    nvrhi::IBuffer *_windData = nullptr;
    nvrhi::TextureHandle _noAmbientOcclusion;
    // The GGX lobe's integrals by (n.v, roughness): the split sum's scale and
    // bias, and the per-light lobe's directional albedo. Owned here because
    // every lit fragment reads it, probe or no probe.
    nvrhi::TextureHandle _brdfTable;
    // Trilinear and clamped, for the table and the environment cube.
    nvrhi::SamplerHandle _clampSampler;

    // CPU-built indirect draw-command buffer (stage E): one
    // DrawIndexedIndirectArguments per instanced batch, rebuilt and multi-drawn
    // each frame. Grown geometrically like the instance buffer; not a plain
    // Render::Buffer since it is an indirect-args buffer (isDrawIndirectArgs), not
    // a structured SRV. Owned by the pass.
    mutable nvrhi::BufferHandle _indirectBuffer;
    mutable uint32_t _indirectCapacity = 0;                     // in commands

    // Per-frame scratch for Submit, kept across frames so the steady state costs
    // no allocations: clear() preserves capacity.
    mutable std::vector<InstanceData>                        _scratchInstances;
    mutable std::vector<nvrhi::DrawIndexedIndirectArguments> _scratchCommands;
    mutable std::vector<const MeshBuffer *>                  _scratchBatchMeshes;
    mutable std::vector<MeshPipeline>                        _scratchBatchPipelines;
};
} /* namespace Assisi::Render */
