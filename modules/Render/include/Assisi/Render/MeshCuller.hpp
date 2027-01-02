/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file MeshCuller.hpp
/// @brief GPU-driven draw-list build (mesh-material stage F1): a compute pass
///        (mesh_cull.comp) frustum-culls every scene object and fills the
///        per-instance records + each batch command's instanceCount, so the CPU
///        issues one drawIndexedIndirect instead of extracting/sorting a draw
///        list per frame.
///
/// Two halves, split so the CPU-side packing is unit-testable without a device:
///   - `CullTableBuilder` (pure): turns a set of (mesh, world matrix, resolved
///     materials) into the four flat GPU input arrays — deduping meshes into a
///     descriptor table and flattening per-object material slots.
///   - `MeshCuller` (device): owns the GPU buffers + the compute pipeline;
///     uploads the tables, dispatches the cull, and exposes the output
///     instance/indirect/count buffers for `MeshPass::SubmitIndirect`.
///
/// The cull is frustum-only (no occlusion). Each surviving object picks its LOD
/// level from its on-screen size — the CPU path's measurement, thresholded
/// plainly, since there is no per-object memory here to hold a dead band with —
/// unless the CPU named one for it. The CPU extract/sort path stays behind a
/// runtime toggle as the reference to validate this against.

#include <array>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nvrhi/nvrhi.h>

#include <Assisi/Geometry/MeshData.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/Buffer.hpp>
#include <Assisi/Render/ComputeShader.hpp>
#include <Assisi/Render/DrawItem.hpp>
#include <Assisi/Render/Sway.hpp>

namespace Assisi::Render
{
class MeshBuffer;
class Material;

// ---- GPU input structs (std430) — must match mesh_cull.comp's Object/MeshDesc/
// Lod/SubMesh. All vec3 data rides in vec4 for std430 alignment. ---------------

/// @brief GpuObject::lodLevel for an object whose level the cull shader measures
/// rather than being told. Must match mesh_cull.comp's MEASURE_LOD.
inline constexpr uint32_t kMeasureLod = 0xFFFFFFFFu;

/// @brief Levels the cull pass tallies survivors at; deeper chains fold into the
/// last. Must match mesh_cull.comp's LOD_BUCKETS.
inline constexpr uint32_t kCullLodBuckets = 8;

/// @brief One scene object: an entity's placed mesh. `model` is its world
/// matrix; `meshDescIndex` selects its geometry; the material slice
/// [materialBase, materialBase+materialCount) resolves each submesh's slot.
struct GpuObject
{
    glm::mat4 model{1.f};
    uint32_t meshDescIndex = 0;
    uint32_t materialBase  = 0;  ///< Into CullTables::objectMaterials.
    uint32_t materialCount = 0;  ///< == the mesh's material-slot count.
    /// The level the CPU named, already clamped to the mesh's chain, or
    /// kMeasureLod for the shader to pick from the object's size on screen.
    uint32_t lodLevel      = 0;
    InstanceSway sway{};
    uint32_t _pad0 = 0;
    uint32_t _pad1 = 0;
};
static_assert(sizeof(GpuObject) == 96, "GpuObject must match mesh_cull.comp's std430 Object.");

/// @brief One mesh's geometry record: arena base offsets, its LOD chain (into
/// CullTables::lods), and local-space bounds for culling.
///
/// The bounds are the whole mesh's at every level. Selection measures them, and
/// a level whose pick changed the bounds it was picked from would oscillate.
struct GpuMeshDesc
{
    glm::vec4 sphere{0.f};  ///< xyz = local center, w = radius.
    glm::vec4 aabbMin{0.f}; ///< xyz = local AABB min.
    glm::vec4 aabbMax{0.f}; ///< xyz = local AABB max.
    uint32_t vertexBase = 0;
    uint32_t indexBase  = 0;
    uint32_t firstLod   = 0; ///< Into CullTables::lods; LOD0 first.
    uint32_t lodCount   = 0; ///< At least 1.
};
static_assert(sizeof(GpuMeshDesc) == 64, "GpuMeshDesc must match mesh_cull.comp's std430 MeshDesc.");

/// @brief One level of a mesh's chain: its submesh run and the screen size it
/// holds down to.
struct GpuLod
{
    uint32_t firstSubmesh = 0; ///< Into CullTables::submeshes (== the global batch index).
    uint32_t submeshCount = 0;
    /// Resolved on the CPU, the default standing in where nothing was authored,
    /// so the shader compares against a number and nothing else.
    float screenSizeThreshold = 0.f;
    uint32_t _pad0 = 0;
};
static_assert(sizeof(GpuLod) == 16, "GpuLod must match mesh_cull.comp's std430 Lod.");

/// @brief One submesh: a mesh-local index range and the material slot it draws.
struct GpuSubMesh
{
    uint32_t indexOffset  = 0; ///< Mesh-local; + meshDesc.indexBase = arena start index.
    uint32_t indexCount   = 0;
    uint32_t materialSlot = 0;
    uint32_t _pad0        = 0;
};
static_assert(sizeof(GpuSubMesh) == 16, "GpuSubMesh must match mesh_cull.comp's std430 SubMesh.");

/// @brief Material index the CPU packs for a slot the MeshRenderer left
/// unresolved; the cull shader skips that submesh instead of drawing it with a
/// wrong material (mirrors the CPU path's `material == nullptr` skip). Must match
/// mesh_cull.comp's NO_MATERIAL.
inline constexpr uint32_t kNoMaterial = 0xFFFFFFFFu;

/// @brief The MeshPipeline a slot's material draws through, packed into the top
/// two bits of its CullTables::objectMaterials entry. It is how the cull shader
/// picks which block of the command table an instance packs into, since a batch is
/// one draw and a draw is one pipeline. The shader strips it before the id reaches
/// the instance record. Must match mesh_cull.comp's PIPELINE_SHIFT / ID_MASK.
///
/// The field rides in the top bits, which no material id reaches
/// (AssetCache::kMaxMaterials is orders below) and which the kNoMaterial sentinel
/// is checked for first.
inline constexpr uint32_t kCullMaterialPipelineShift = 30;
inline constexpr uint32_t kCullMaterialIdMask        = (1u << kCullMaterialPipelineShift) - 1u;
static_assert(kMeshPipelineCount <= 4, "the packed pipeline field is two bits wide");

/// @brief Pack a material id with the pipeline its draws belong to.
[[nodiscard]] inline constexpr uint32_t EncodeCullMaterial(uint32_t materialId, MeshPipeline pipeline)
{
    return (materialId & kCullMaterialIdMask) | (static_cast<uint32_t>(pipeline) << kCullMaterialPipelineShift);
}

/// @brief What a slot holding @p material packs as. kNoMaterial when the culled
/// draws skip it: unresolved, or see-through, which the blended pass draws
/// sorted on the CPU. Otherwise its id with Material::Pipeline, the one place a
/// material's properties decide where it draws, so this path and the CPU draw
/// list cannot disagree about the same material.
[[nodiscard]] uint32_t CullMaterialFor(const Material *material);

/// @brief The pipeline packed into @p encoded. Undefined for kNoMaterial, which
/// callers reject first.
[[nodiscard]] inline constexpr MeshPipeline CullMaterialPipeline(uint32_t encoded)
{
    return static_cast<MeshPipeline>(encoded >> kCullMaterialPipelineShift);
}

/// @brief One indirect draw command == VkDrawIndexedIndirectCommand /
/// nvrhi::DrawIndexedIndirectArguments (five packed 32-bit fields). The CPU builds
/// one per distinct (mesh, submesh) batch as a template (instanceCount 0,
/// firstInstance = the batch's reserved instance base); the cull shader grows
/// instanceCount and scatters records into [firstInstance, firstInstance+count).
struct GpuDrawArgs
{
    uint32_t indexCount    = 0;
    uint32_t instanceCount = 0;
    uint32_t firstIndex    = 0;
    int32_t vertexOffset  = 0;
    uint32_t firstInstance = 0;
};
static_assert(sizeof(GpuDrawArgs) == 20, "GpuDrawArgs must match VkDrawIndexedIndirectCommand's packed layout.");

/// @brief The flat host arrays the culler uploads, built once per frame.
/// After Finalize(): @ref batchTemplates sizes the indirect buffer, and
/// @ref drawCapacity (the pre-cull instance upper bound) sizes the instance buffer.
struct CullTables
{
    std::vector<GpuObject>   objects;
    std::vector<GpuMeshDesc> meshDescs;
    std::vector<GpuLod>      lods;
    /// Every level's submeshes; each is one batch.
    std::vector<GpuSubMesh>  submeshes;
    std::vector<uint32_t>    objectMaterials;
    /// The draw-command templates, filled by Finalize: one per (batch, live
    /// pipeline). Each live pipeline's commands form one contiguous block in
    /// MeshPipeline order, so a block draws in one multi-draw. The indirect buffer
    /// is uploaded from this each frame; the cull pass grows each instanceCount.
    std::vector<GpuDrawArgs> batchTemplates;
    /// Instance slots reserved across every object — the pre-cull upper bound on
    /// instance records, so it sizes the instance buffer. An object reserves a slot
    /// for each submesh of every level it could land on: its named level, or the
    /// whole chain when the shader measures it, and there a second slot in the
    /// masked block if it could be drawn fading.
    uint32_t drawCapacity = 0;
    /// Bit p set when some gathered material draws through MeshPipeline p. A scene
    /// that places only ordinary opaque materials lights one bit and pays for one
    /// block, exactly as it did before any of the others existed.
    uint32_t pipelineMask = 0;
    /// How far above the least size of a level a measured object starts to fade
    /// to the next, as a share of that size, or zero to change in one step. Kept
    /// with the tables because they hold the room for the objects that do.
    float fadeStretch = 0.f;

    /// @brief Number of batches == distinct (mesh, submesh) pairs. Each becomes one
    /// draw command per live pipeline.
    [[nodiscard]] uint32_t BatchCount() const { return static_cast<uint32_t>(submeshes.size()); }

    /// @brief Whether any gathered material draws through @p pipeline.
    [[nodiscard]] bool UsesPipeline(MeshPipeline pipeline) const
    {
        return (pipelineMask & (1u << static_cast<uint32_t>(pipeline))) != 0u;
    }

    /// @brief Draw commands in @p pipeline's block: every batch when it is live —
    /// a mesh cannot be known to have no surviving instance until the cull has
    /// run — and none at all when it is not.
    [[nodiscard]] uint32_t CommandCount(MeshPipeline pipeline) const
    {
        return UsesPipeline(pipeline) ? BatchCount() : 0u;
    }

    /// @brief Where @p pipeline's block starts in batchTemplates: past every live
    /// block below it, so a dead pipeline costs no commands and no gap.
    [[nodiscard]] uint32_t CommandBase(MeshPipeline pipeline) const
    {
        uint32_t base = 0;
        for (uint32_t i = 0; i < static_cast<uint32_t>(pipeline); ++i)
        {
            base += CommandCount(static_cast<MeshPipeline>(i));
        }
        return base;
    }

    /// @brief Total draw commands across every live block.
    [[nodiscard]] uint32_t TotalCommandCount() const
    {
        uint32_t total = 0;
        for (uint32_t i = 0; i < kMeshPipelineCount; ++i)
        {
            total += CommandCount(static_cast<MeshPipeline>(i));
        }
        return total;
    }

    bool Empty() const { return objects.empty(); }
    void Clear();
};

/// @brief A mesh's geometry as the culler needs it — local bounds, arena base
/// offsets, its submeshes, and the LOD chain over them. The POD the descriptor
/// table is packed from, so the packing core (AddInstanceRaw) is device-free and
/// unit-testable.
struct MeshGeometry
{
    glm::vec4 sphere{0.f};  ///< xyz = local center, w = radius.
    glm::vec4 aabbMin{0.f}; ///< xyz = local AABB min.
    glm::vec4 aabbMax{0.f}; ///< xyz = local AABB max.
    uint32_t vertexBase = 0;
    uint32_t indexBase  = 0;
    std::span<const GpuSubMesh> submeshes; ///< The mesh's submeshes, in mesh order.
    /// Ranges into @ref submeshes, LOD0 first. Empty is one level spanning every
    /// submesh — what a factory primitive looks like.
    std::span<const Geometry::LodRange> lods;
};

/// @brief Accumulates a frame's @ref CullTables from per-instance inputs, deduping
/// meshes into the descriptor table. The packing core (@ref AddInstanceRaw) is
/// device-free so it is unit-testable; the @ref MeshBuffer overload adapts a
/// resolved mesh + materials onto it.
class CullTableBuilder
{
public:
    /// @brief Drops all accumulated tables and the mesh dedup map for a new frame,
    /// whose measured objects fade over @p fadeStretch.
    void Reset(float fadeStretch = 0.f);

    /// @brief Packing core (no device types). Interns @p meshKey's @p geometry —
    /// its whole chain — into the descriptor table on first sight, reusing it for
    /// later instances of the same key, then appends one object at @p model whose
    /// material slots are @p materialIds (element i = slot i's Material::Id packed
    /// with its pipeline by EncodeCullMaterial, or kNoMaterial when unresolved →
    /// that submesh is skipped by the cull shader). No-op if @p geometry has no
    /// submeshes. @p meshKey is any stable per-mesh identity.
    ///
    /// @p level is the level the object draws at, clamped to the end of the
    /// chain so one level named for a whole frame serves chains of every depth,
    /// or kMeasureLod for the shader to pick. A chain of one level is named onto
    /// it whatever was asked: there is nothing to measure.
    void AddInstanceRaw(const void *meshKey, const MeshGeometry &geometry, const glm::mat4 &model,
                        std::span<const uint32_t> materialIds, uint32_t level = kMeasureLod);

    /// @brief Adds one object drawing @p mesh at @p model, resolving each of the
    /// mesh's material slots from @p slotMaterials (element i = slot i's Material,
    /// or null/short = unresolved → skipped). Extracts @p mesh's geometry and its
    /// materials' ids and delegates to AddInstanceRaw, @p level included. No-op if
    /// @p mesh is null or has no submeshes. @p sway is how the wind moves it.
    void AddInstance(const MeshBuffer *mesh, const glm::mat4 &model, std::span<const Material *const> slotMaterials,
                     uint32_t level = kMeasureLod, InstanceSway sway = {});

    /// @brief Builds the draw-command templates from the gathered tables. Must be
    /// called once after all AddInstance* calls and before the tables are uploaded:
    /// each (distinct (mesh, submesh), pipeline) becomes one template with
    /// instanceCount 0 and a reserved contiguous instance region, so the cull pass
    /// can atomically pack instances into it.
    ///
    /// A region holds a slot for every object that could land in it: those named
    /// onto its level, and every measured object of its mesh, since which level
    /// those land on is only known once the pass has run. The regions are sized to
    /// that rather than to the mesh's whole object count at every level, so a
    /// scene with one cutout material, or a forced level, reserves nothing that
    /// nothing writes.
    void Finalize();

    [[nodiscard]] const CullTables &Tables() const { return _tables; }

private:
    /// @brief The levels @p obj could draw at: its own, or its mesh's whole chain
    ///        when the shader measures it. As [first, first + count) into
    ///        _tables.lods.
    [[nodiscard]] std::pair<uint32_t, uint32_t> ReachableLods(const GpuObject &obj) const;

    /// @brief Whether @p obj may be drawn as two levels at once.
    [[nodiscard]] bool CanFade(const GpuObject &obj) const;

    CullTables _tables;
    std::unordered_map<const void *, uint32_t> _meshIndex;
    // Instance slots each command template needs, parallel to
    // _tables.batchTemplates. Reused scratch, filled by Finalize.
    std::vector<uint32_t> _batchReserve;

    // Reused scratch so the MeshBuffer overload doesn't allocate per instance:
    // the extracted submeshes and material ids fed to AddInstanceRaw.
    std::vector<GpuSubMesh> _submeshScratch;
    std::vector<uint32_t>   _materialScratch;
};

/// @brief The camera the cull pass tests and measures against, for one frame.
struct CullView
{
    std::array<glm::vec4, 6> frustumPlanes{}; ///< Inward normals, normalised.
    glm::vec3 cameraPosition{0.f};
    /// Tangent of half the vertical field of view. Zero measures nothing, and
    /// a measured object then draws at LOD0.
    float tanHalfFovY = 0.f;
    /// Multiplies the measured size before it meets the thresholds.
    float lodBias = 1.f;
};

/// @brief Owns the GPU buffers + compute pipeline for the mesh cull pass and runs
/// it. Buffers grow geometrically; a growth rebuilds the cull binding set (and,
/// via the swapped instance-buffer handle, the mesh pass's global set).
class MeshCuller
{
public:
    MeshCuller() = default;

    /// @brief Loads mesh_cull.comp and allocates the initial buffers.
    /// @return false if the compute shader failed to build.
    [[nodiscard]] bool Initialize(nvrhi::IDevice *device);

    /// @brief Uploads @p tables and @p view, clears the draw counter, and
    /// dispatches the cull (one thread per object). @p frustumCull=false skips the
    /// frustum test so every object survives — the GPU-path analogue of the CPU
    /// cull toggle; measured objects still pick their level. No-op when @p tables
    /// is empty. After this call the output buffers hold the frame's draws for
    /// MeshPass::SubmitIndirect.
    void Cull(nvrhi::ICommandList *commandList, const CullView &view, const CullTables &tables, bool frustumCull);

    /// @brief The instance-data buffer the cull pass wrote (UAV) and the mesh pass
    /// reads by gl_InstanceIndex (SRV). Handle stable unless a growth swapped it.
    [[nodiscard]] nvrhi::IBuffer *InstanceBuffer() const { return _instanceBuffer.NativeBuffer(); }
    /// @brief The indirect-command buffer: one DrawIndexedIndirectArguments per
    /// (batch, pipeline), uploaded as templates each frame and grown (instanceCount)
    /// by the cull pass. Drawn as one plain drawIndexedIndirect per pipeline half.
    [[nodiscard]] nvrhi::IBuffer *IndirectBuffer() const { return _indirectBuffer; }
    /// @brief Indirect commands in each MeshPipeline's block, in pipeline order —
    /// zero for a pipeline the frame placed no material for. The blocks are
    /// contiguous and in the same order, so a block's offset is the sum of those
    /// before it. CPU-known, so no count buffer.
    [[nodiscard]] const std::array<uint32_t, kMeshPipelineCount> &CommandCounts() const { return _lastCommandCounts; }

    /// @brief Instances the cull pass actually emitted (survivors), read back from
    /// the GPU stats buffer with a few frames' latency — so culling is observable
    /// (falls below the candidate count as geometry is culled). Reports the
    /// candidate total until the readback ring is primed.
    [[nodiscard]] uint32_t SurvivorInstanceCount() const;
    /// @brief Live batches the cull pass emitted (distinct (mesh, submesh) with ≥1
    /// surviving instance), read back alongside the instance count — the coalesced
    /// draw count.
    [[nodiscard]] uint32_t SurvivorBatchCount() const;
    /// @brief Objects the frustum test rejected, read back alongside the
    /// instance count. Zero until the readback ring is primed.
    [[nodiscard]] uint32_t CulledObjectCount() const { return _lastCulledObjects; }
    /// @brief Surviving objects at each LOD level, LOD0 first, deeper levels
    /// folded into the last bucket — read back alongside the instance count.
    /// Counted per object that drew anything, not per submesh. All zero until the
    /// readback ring is primed: which level anything landed on is only known
    /// once the pass has run.
    [[nodiscard]] const std::array<uint32_t, kCullLodBuckets> &SurvivorLodCounts() const
    {
        return _lastSurvivorLods;
    }
    /// @brief The reserved instance total for the last Cull (== tables.drawCapacity).
    /// Above the number of (object, submesh) pairs once objects are measured,
    /// since each reserves at every level it could land on.
    [[nodiscard]] uint32_t CandidateInstanceCount() const { return _lastMaxDraws; }

    [[nodiscard]] bool IsValid() const { return _cullShader.IsValid(); }

private:
    /// @brief Grows @p buffer to hold @p neededElements of @p stride bytes if it
    /// can't already; sets @p _bindingSetDirty on a (re)allocation.
    void EnsureInput(Buffer &buffer, uint32_t stride, uint32_t neededElements, const char *debugName);
    /// @brief Grows the output instance buffer (UAV) to @p neededElements records.
    void EnsureInstanceCapacity(uint32_t neededElements);
    /// @brief Grows the indirect buffer to hold @p neededCommands batch commands,
    /// and creates the stats + readback buffers on first call.
    void EnsureIndirectCapacity(uint32_t neededCommands);
    /// @brief (Re)builds the cull binding set from the current buffer handles.
    void RebuildBindingSet();

    nvrhi::IDevice *_device = nullptr;
    ComputeShader _cullShader;

    // Input SRV buffers (host-uploaded each Cull).
    Buffer _objectBuffer;
    Buffer _meshDescBuffer;
    Buffer _lodBuffer;
    Buffer _submeshBuffer;
    Buffer _objectMaterialBuffer;

    // The frame's CullView, as a constant buffer: it does not fit beside the
    // counts in the push-constant block, which NVRHI caps at 128 bytes.
    nvrhi::BufferHandle _viewConstants;

    // Output buffers. The instance buffer is a structured UAV (compute) + SRV
    // (mesh pass). The indirect buffer is a structured UAV that is also
    // drawIndirectArgs: uploaded with the CPU-built templates each frame, its
    // instanceCount grown atomically by the cull pass, then read as indirect args.
    // The stats buffer (survivor instances, live batches, culled objects, then
    // survivors per LOD bucket) is a UAV cleared and grown by the pass, read back
    // for the overlay.
    // All keepInitialState-seeded
    // so NVRHI tracks + barriers UAV↔IndirectArgument (and UAV↔CopyDest on upload).
    Buffer _instanceBuffer;
    nvrhi::BufferHandle _indirectBuffer;
    nvrhi::BufferHandle _statsBuffer;
    uint32_t _indirectCapacity = 0;            // in commands

    nvrhi::BindingSetHandle _cullBindingSet;
    bool _bindingSetDirty = true;

    uint32_t _lastMaxDraws = 0; // candidate instance total (drawCapacity) of the last Cull
    // Indirect commands per pipeline block of the last Cull, in pipeline order.
    std::array<uint32_t, kMeshPipelineCount> _lastCommandCounts{};

    // GPU→CPU readback of the survivor stats, for the overlay. A small ring of
    // CPU-readable copies: each frame copies _statsBuffer into the current slot
    // and maps the slot from kReadbackFrames ago (safely retired) — a few frames
    // stale but never stalls the GPU. Ring depth ≥ frames the swapchain keeps in
    // flight.
    static constexpr uint32_t kReadbackFrames = 3;
    nvrhi::BufferHandle _statsReadback[kReadbackFrames];
    uint32_t _readbackCursor        = 0;
    uint32_t _readbackPrimed        = 0;                  // writes so far; < kReadbackFrames = not yet safe to read
    uint32_t _lastSurvivorInstances = 0;
    uint32_t _lastSurvivorBatches   = 0;
    uint32_t _lastCulledObjects     = 0;
    std::array<uint32_t, kCullLodBuckets> _lastSurvivorLods{};
};

} // namespace Assisi::Render
