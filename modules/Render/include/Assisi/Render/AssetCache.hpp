/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file AssetCache.hpp
/// @brief Cache resolving stable asset ids to shared GPU meshes, textures, and
///        materials.
///
/// The game holds stable GUIDs (`AssetId`) on its components (see MeshRenderer);
/// the AssetCache turns those ids into concrete GPU resources, deduplicating so
/// entities that name the same asset share one upload. It owns every mesh,
/// texture, and material it hands out, so the pointers it returns stay valid
/// until Clear().
///
/// The decoded data comes from the installed AssetSource, which is the source
/// tree in the editor and a pak in a shipped game; the cache does not know which.
/// Reserved built-in ids are generated here instead: the `prim://` meshes, and
/// the solid-colour textures (white, linear white, flat normal) that stand in for
/// a material's empty channels — engine assets that live in this same cache, so a
/// device rebuild regenerates them uniformly.
///
/// A nil mesh draws as the unit cube, a fresh component's default; an unknown
/// built-in, or a mesh that fails to load, draws as the ERROR sign
/// (`prim://error`) so the entity still renders and the missing file shows; a
/// material that fails falls back to a neutral one; a texture that fails draws
/// as an error pattern.

#include <array>
#include <optional>
#include <expected>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nvrhi/nvrhi.h>

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Core/JobSystem.hpp>
#include <Assisi/Geometry/MaterialChannels.hpp>
#include <Assisi/Geometry/MaterialData.hpp>
#include <Assisi/Geometry/MeshData.hpp>
#include <Assisi/Render/AssetSource.hpp>
#include <Assisi/Render/Buffer.hpp>
#include <Assisi/Render/GeometryArena.hpp>
#include <Assisi/Render/Impostor.hpp>
#include <Assisi/Render/Material.hpp>
#include <Assisi/Render/MeshBuffer.hpp>
#include <Assisi/Render/SkinScratch.hpp>
#include <Assisi/Render/Texture.hpp>

namespace Assisi::Render
{
class AssetCache
{
public:
    AssetCache() = default;

    /// @brief Bind to a device + job system, register the built-in `prim://` mesh
    /// and texture primitives, and build the fallback material. Must be called
    /// before any Resolve* call. @p jobs drives async mesh/material loading (mesh
    /// import + image decode run on its workers; GPU upload + publish on the main
    /// thread — see ResolveMesh/ResolveMaterial). @p textureColorSpace is the
    /// default colour space for ResolveTexture calls that don't specify one — Srgb
    /// for scene albedo, Linear for textures shown straight through ImGui.
    void Initialize(nvrhi::IDevice *device, Core::JobSystem *jobs,
                    Image::ColorSpace textureColorSpace = Image::ColorSpace::Srgb);

    /// @brief Tell the cache whether the device can sample block-compressed
    ///        textures. Without it every channel is asked for uncompressed, and a
    ///        source that only holds compressed textures draws the error pattern.
    void SetTextureCompressionSupported(bool supported) { _textureCompressionSupported = supported; }

    /// @brief Resolves a mesh id to a cached MeshBuffer. Built-in primitives (e.g.
    /// `prim://cube`) resolve synchronously. A mesh **file** imports on a worker
    /// thread: the first resolve kicks the load and returns **nullptr** ("still
    /// loading" — the caller shows a placeholder); once the import finishes and
    /// uploads (on the main thread), subsequent resolves return the buffer. A nil
    /// id resolves to the unit cube; an unknown built-in id, or a file that fails
    /// to load, to the ERROR sign (`prim://error`). The pointer stays valid until
    /// Clear(). Poll again (see HasPendingLoads) until a loading mesh becomes
    /// non-null.
    const MeshBuffer *ResolveMesh(const Core::AssetId &id);

    /// @brief Keeps @p posed — one skinned instance of @p source — drawing from a
    ///        range of the arena that is its own, for this frame.
    ///
    /// A @p posed that already holds a range keeps it; otherwise it gets a free
    /// range of the right size, or a new one, under a new mesh id. False when
    /// @p source cannot be posed (no skin), leaving @p posed untouched. A range
    /// not kept by the next EndSkinFrame is free for the next instance.
    bool KeepPosedInstance(const MeshBuffer &source, MeshBuffer &posed);

    /// @brief Ends a frame of KeepPosedInstance calls: every range nothing kept
    ///        becomes free.
    void EndSkinFrame();

    /// @brief Resolves a texture id in an explicit colour space and format, its
    /// mips keeping their coverage at @p alphaCutoff when that is not zero (see
    /// AssetSource::LoadTexture). The cache is keyed on all four, so the same
    /// image can be resident as an sRGB colour map and as a linear data map, as
    /// BC5 for one channel and BC7 for another, and cut at two cutoffs, without
    /// any of them clobbering the others.
    /// A nil id returns null; one that fails to load draws the error pattern (after
    /// a warning). The reserved solid-colour textures (white / white-linear /
    /// flat-normal) resolve here too, in their own fixed colour space and always
    /// uncompressed. A successful pointer stays valid until Clear().
    const Texture *ResolveTexture(const Core::AssetId &id, Image::ColorSpace colorSpace, Image::PixelFormat format,
                                  float alphaCutoff);

    /// @brief Resolves a `.amat` material id to a cached Material. The `.amat` is
    /// parsed on the main thread; its **images decode on a worker thread**, so the
    /// first resolve kicks the load and returns the neutral **fallback** material
    /// meanwhile — a model whose material isn't ready yet renders with the fallback
    /// white look. Once the material's images are decoded and uploaded (publish, on
    /// the main thread) the real material is built and later resolves return it. A
    /// nil/unknown id, or a file that fails to load/parse, stays on the fallback.
    /// Never null; the pointer stays valid until Clear(). Poll again (see
    /// HasPendingLoads) until a loading material upgrades from the fallback.
    const Material *ResolveMaterial(const Core::AssetId &id);

    /// @brief The material @p slot of mesh @p meshId draws with when an entity
    ///        overrides nothing, or nil if the mesh is not resident or has no such slot.
    ///
    /// Read from the mesh as it loaded, so a slot's default is known exactly when
    /// the mesh is, whichever source it came from.
    [[nodiscard]] Core::AssetId SlotMaterial(const Core::AssetId &meshId, std::uint32_t slot) const;

    /// @brief Replace a resident mesh's slot defaults. For the editor, after a
    ///        reimport rewrites what a mesh's slots bind; a no-op for a mesh that
    ///        is not resident, which picks the new binding up when it loads.
    void SetSlotMaterials(const Core::AssetId &meshId, std::vector<Core::AssetId> slotMaterials);

    /// @brief The vertices and indices of the built-in mesh @p id, such as
    ///        `prim://quad`, built anew; nullopt for an id naming none. For
    ///        what needs a primitive's shape on the CPU, such as a ray cast
    ///        onto a screen shown on one.
    [[nodiscard]] static std::optional<Geometry::MeshData> PrimitiveMeshData(const Core::AssetId &id);

    // --- Textures the cache does not own ----------------------------------
    //
    // A UI screen shown on a surface in the world draws into a texture its
    // owner makes and keeps. A material reads a texture by its bindless slot,
    // so such a texture needs one, but not one Clear() wipes on a level load:
    // its owner decides how long it lasts.

    /// @brief Slots at the top of the bindless table kept for textures the
    ///        cache does not own. Clear() leaves them alone.
    static constexpr uint32_t kLentTextureSlots = 64u;

    /// @brief Puts @p texture, read as @p viewFormat, in a slot of its own;
    ///        nullopt, logged, when every lent slot is taken or the slot cannot
    ///        be written.
    ///
    /// @p viewFormat may differ from the texture's own when it was made
    /// typeless: a UI target holds display values written as plain RGBA8 and
    /// is read through an sRGB view, so the scene decodes them to light.
    /// The texture must outlive every frame that reads the slot.
    [[nodiscard]] std::optional<uint32_t> LendTextureSlot(nvrhi::ITexture *texture, nvrhi::Format viewFormat);

    /// @brief Gives a lent slot back. It reads a plain default texture until
    ///        lent again, so a frame still drawing with it reads nothing freed.
    void ReturnTextureSlot(uint32_t slot);

    /// @brief @p base as it looks with its base colour and emissive channels
    ///        showing the texture in lent slot @p textureSlot: everything else,
    ///        how strongly it glows included, is @p base's. Made once per base
    ///        and slot, and kept until Clear(). Never null.
    ///
    /// A factor edit to @p base (UpdateMaterialFactors) reaches it too.
    const Material *ResolveShownMaterial(const Material &base, uint32_t textureSlot);

    /// @brief The neutral fallback material (id 0): white albedo, metallic 0,
    /// roughness 0.6 — the engine's pre-material look, also shown while a real
    /// material is still loading. Never null.
    const Material *FallbackMaterial() const { return &_fallbackMaterial; }

    // --- Live editing (the editor's material panel) -----------------------
    //
    // A material's factors and its texture channels are edited by the same panel
    // but cannot be applied the same way, because a channel change is the one
    // thing that invalidates the resolved bindless slots baked into the row.
    // Hence the split: the cheap path stays cheap, and the expensive path is
    // named so a caller cannot take it by accident.

    /// @brief Rewrite a resident material's constants row from @p data, keeping
    /// its id and its already-resolved textures. Returns false if @p id names no
    /// resident material (nothing is written).
    ///
    /// For factor edits only — @p data's texture channels are ignored, since the
    /// bindless slots in the row come from the resolved textures rather than
    /// from the ids. The material's id is its row, so every draw already
    /// referencing it picks the new values up with no re-resolve, and no binding
    /// set is touched. That is what makes a drag in the editor land on screen
    /// the same frame.
    ///
    /// Unlike a load-time row write, this rewrites a row the scene is actively
    /// drawing from, on its own immediately-submitted command list. Ordering
    /// against an in-flight frame's reads is not fenced, so a value can land one
    /// frame late; it cannot tear a row, because a row is one write.
    bool UpdateMaterialFactors(const Core::AssetId &id, const Geometry::MaterialData &data);

    /// @brief Build @p data as the material for @p id under a **fresh id**,
    /// resolving its texture channels, creating the cache entry if @p id is not
    /// resident yet. Returns false only if @p id names no asset at all.
    ///
    /// For texture-channel edits, where the bindless slots baked into the row are
    /// stale and the new channels have to be loaded and registered. Takes the
    /// material by value rather than re-reading the `.amat`, so an unsaved edit
    /// is as live as a saved one.
    ///
    /// Creating the entry is what makes a *newly authored* material editable at
    /// all: nothing has resolved it yet, and the ordinary resolve path only kicks
    /// an async load and hands back the fallback meanwhile, so an editor waiting
    /// for residency would wait for a disk read of a file the edits have not
    /// reached.
    ///
    /// A new row rather than the old one, deliberately: the row's texture indices
    /// are changing, and rewriting them in place would change them underneath an
    /// in-flight frame already reading that row. The old row is abandoned — ids
    /// are dense and never recycled, so a session that rewires channels thousands
    /// of times can exhaust the table and saturate onto the fallback (see
    /// MintMaterialId). Clear() resets that.
    ///
    /// The cache entry is rebuilt in place, so pointers previously handed out for
    /// this material stay valid and pick the new id up on their own — no scene
    /// re-resolve is needed. Channel textures load **synchronously** here, unlike
    /// the async first resolve: this runs on an explicit authoring action, where a
    /// brief stall is better than a frame of the fallback material.
    bool ReloadMaterial(const Core::AssetId &id, const Geometry::MaterialData &data);

    /// @brief The impostor kept for @p subject, or null. The pointer stays valid
    /// until Clear().
    [[nodiscard]] const Impostor *FindImpostor(const ImpostorSubject &subject) const;

    /// @brief What an impostor is made of (see ImpostorMaker).
    struct ImpostorParts
    {
        ImpostorSubject subject;
        Geometry::MeshData card;
        /// The card's material, but for its textures, which are the photos.
        Geometry::MaterialData look;
        ImpostorPhotos photos;
        std::vector<MaterialConstants> taken;
        uint32_t photoSize = 0u;
    };

    /// @brief Keeps an impostor, in place of one already kept for its subject.
    ///
    /// Replacing one waits for the graphics card to finish the frames that draw
    /// it, which is felt. It happens only when a material or the player's
    /// settings change.
    void KeepImpostor(const ImpostorParts &parts);

    /// @brief The format photos' colour is to be handed over in: compressed, unless
    /// the device cannot sample it.
    [[nodiscard]] Image::PixelFormat PhotoFormat() const { return EffectiveFormat(Image::PixelFormat::Bc7); }

    /// @brief Whether any async mesh/material load is still in flight — decoding on
    /// a worker, OR decoded and waiting in the publish queue for its GPU upload (a
    /// path stays in _meshLoading/_materialLoading until it is actually resident, so
    /// this is inclusive of queued-but-not-yet-published work). The app re-resolves
    /// its scene's MeshRenderers each frame while this is true, so components upgrade
    /// (placeholder→mesh, fallback→real material) as loads land.
    bool HasPendingLoads() const { return !_meshLoading.empty() || !_materialLoading.empty(); }

    /// @brief How many async mesh/material loads are still in flight (decoding or
    /// queued for publish — see HasPendingLoads). Cache-wide (not per scene). Lets a
    /// preload show a streaming-progress percentage by comparing against the count
    /// captured when its resolve began.
    std::size_t PendingLoadCount() const { return _meshLoading.size() + _materialLoading.size(); }

    /// @brief Drain decoded-and-waiting asset uploads into the GPU under a per-frame
    /// budget, recording them all into one shared command list and submitting it
    /// once. Async decode continuations are O(1) (they only enqueue a publish); the
    /// actual GPU work — the writeTexture staging memcpy, arena writes, material-row
    /// writes — happens here, on the main thread, at the caller's frame safe point
    /// (after DrainMain, before RenderFrame). Publishes up to @p byteBudget bytes or
    /// @p timeBudgetMs milliseconds of work, whichever first (always at least one, so
    /// an oversized asset can't wedge the queue), and carries the rest to next frame.
    /// A whole material (its channels + row) is one indivisible publish, so a model
    /// never appears half-textured. No-op when nothing is queued. Main thread only.
    void PumpPublishes(double timeBudgetMs, std::size_t byteBudget);

    /// @brief Cap on how many mesh/material loads decode concurrently. Streaming a
    /// whole level fans out one job per asset; letting them all run saturates
    /// every worker core in a burst and starves the main render thread (frame
    /// spikes during a load). Capping below the pool size leaves cores for
    /// rendering and physics, spreading the work out. Excess loads queue and start
    /// as running ones finish. Clamped to at least 1.
    void SetMaxConcurrentLoads(std::size_t n) { _maxConcurrentLoads = n < 1 ? 1 : n; }
    [[nodiscard]] std::size_t GetMaxConcurrentLoads() const { return _maxConcurrentLoads; }

    /// @brief The bindless material-texture descriptor table and its layout
    /// (GPU-driven stage D). Every resolved texture holds a slot here; materials
    /// reference channels by index. The MeshPass adds the layout to its pipeline
    /// (register space 1) and binds the table each draw. Stable across Clear()
    /// (the contents reset, the handles do not), so consumers bind once.
    nvrhi::IBindingLayout *BindlessLayout() const { return _bindlessLayout; }
    nvrhi::IDescriptorTable *BindlessTable() const { return _bindlessTable; }

    /// @brief The shared material table (GPU-driven stage D): a structured buffer
    /// whose row `Material::Id()` holds that material's MaterialConstants. Each
    /// per-instance record carries its material's id; the shader fetches the row
    /// by that index, so no per-material binding set is needed. Fixed capacity, so
    /// the handle is stable across Clear() (only the rows are rewritten) — the
    /// MeshPass binds it once. Never null after Initialize().
    nvrhi::IBuffer *MaterialTableBuffer() const { return _materialTable.NativeBuffer(); }

    /// @brief How every vertex of every mesh moves in the wind (see
    ///        GeometryArena::WindBuffer). The handle changes as meshes load.
    nvrhi::IBuffer *WindBuffer() const { return _arena.WindBuffer(); }

    /// @brief Row count of the material table. A material id IS its row, and the
    /// shaders use it as an unchecked index into an SSBO runtime array, so every
    /// id handed to a draw must be < this. See MintMaterialId.
    static constexpr uint32_t kMaxMaterials = 4096u;

    /// @brief Drops every cached mesh, texture, and material, freeing their GPU
    /// resources, and rebuilds the fallback material. Any binding sets referencing
    /// those resources (see MeshPass) must be invalidated in the same breath.
    /// Material ids restart from 1 (they are material-table rows, so they must stay
    /// dense per asset set); mesh ids do not restart.
    void Clear();

private:
    /// @brief Load @p id from the installed source and upload it into @p texture.
    ///
    /// The synchronous load. @p format is what the channel asked for, after
    /// EffectiveFormat has had its say.
    std::expected<void, AssetLoadError> LoadTexture(Texture &texture, const Core::AssetId &id,
                                                    Image::ColorSpace colorSpace, Image::PixelFormat format,
                                                    float alphaCutoff);

    /// @brief How to name @p id in a log line, through the installed source.
    [[nodiscard]] std::string Describe(const Core::AssetId &id) const;

    /// @brief Log the running total of failed textures, once, whenever it moves.
    ///
    /// Called as the publish queue drains, so a load that loses several textures
    /// reports one number instead of a warning per texture in a log that already
    /// runs to hundreds of lines.
    void ReportTextureFailures();

    /// @brief The format a channel asking for @p wanted actually gets.
    ///
    /// Rgba8 whenever the device cannot sample compression, so there is one place
    /// that decision is made and the cache key, the load and the upload cannot
    /// disagree about it.
    [[nodiscard]] Image::PixelFormat EffectiveFormat(Image::PixelFormat wanted) const;

    /// @brief Returns the cached buffer for a reserved primitive mesh id, uploading
    /// it on first use, or null if @p id names no known primitive.
    const MeshBuffer *ResolvePrimitive(const Core::AssetId &id);

    /// @brief Resolves the texture @p data binds to @p channel (or, if nil/failed,
    /// that channel's `prim://` default) returning the texture's slot in the
    /// bindless descriptor table. Sets @p *outPresent to whether the real
    /// (non-fallback) texture was used.
    ///
    /// Takes the material and the channel rather than an id, a colour space and a
    /// cutoff, so none of them can be passed from a different row or material.
    uint32_t ResolveChannel(const Geometry::MaterialData &data, Geometry::MaterialChannel channel,
                            bool *outPresent = nullptr);

    /// @brief Ensures @p texture has a slot in the bindless descriptor table,
    /// assigning and writing one on first call. Returns the slot. The table's
    /// capacity is fixed at creation and never grows, so once it is full every
    /// further texture saturates onto slot 0 (wrong-looking but defined) after a
    /// one-time warning.
    uint32_t RegisterBindlessTexture(Texture &texture);

    /// @brief Uploads @p photo into @p texture and returns its slot, the one it
    /// had if it had one. @pre No frame that reads it is still being drawn.
    uint32_t ShowPhoto(Texture &texture, const Image::DecodedImage &photo, const char *name);

    /// @brief Populates @p material's textures + constants from @p data, assigning
    /// it @p id, then writes its row into the material table.
    void BuildMaterial(Material &material, const Geometry::MaterialData &data, uint32_t id);

    /// @brief Hands out the next material-table row, saturating at row 0 (the
    /// fallback) once the table is full. Ids are used as bindless indices by the
    /// shaders, so an id past the table would be an out-of-bounds GPU read, not a
    /// dropped row — never mint one by incrementing _nextMaterialId directly.
    uint32_t MintMaterialId();

    /// @brief Writes @p material's constants into row Material::Id() of the material
    /// table. Called whenever a material is (re)built. When @p sharedList is non-null
    /// the 96-byte row write is recorded into it (the async publish batcher);
    /// otherwise it runs on a private command list executed here (the synchronous
    /// fallback-material build).
    void WriteMaterialToTable(const Material &material, nvrhi::ICommandList *sharedList = nullptr);

    /// @brief (Re)build the id-0 fallback material from the engine defaults.
    void BuildFallbackMaterial();

    /// @brief Record that the editor's copy of @p id outranks the stored one, so a
    /// load already in flight cannot publish over it.
    void MarkMaterialAuthored(const Core::AssetId &id);

    // A texture cache key: the same image may be resident once per way it is read.
    //
    // The format is part of it, not just the colour space. A normal map and a
    // metallic-roughness map are both linear but want different formats, so a key
    // without the format would hand whichever resolved first to both channels.
    // The cutoff too: a cutout material's colour map keeps its coverage at that
    // cutoff, and a blended or opaque one's is the plain average, zero.
    struct TextureKey
    {
        Core::AssetId id;
        float alphaCutoff = 0.f;
        Image::ColorSpace space;
        Image::PixelFormat format;
        bool operator==(const TextureKey &other) const
        {
            return space == other.space && format == other.format && alphaCutoff == other.alphaCutoff &&
                   id == other.id;
        }
    };
    struct TextureKeyHash
    {
        std::size_t operator()(const TextureKey &key) const
        {
            return std::hash<Core::AssetId>{}(key.id) ^ (static_cast<std::size_t>(key.space) * 0x9e3779b9u)
                   ^ (static_cast<std::size_t>(key.format) * 0x85ebca6bu)
                   ^ (std::hash<float>{}(key.alphaCutoff) * 0xc2b2ae35u);
        }
    };

    // A `prim://` solid-colour texture primitive descriptor.
    struct SolidColor
    {
        unsigned char r, g, b, a;
        Image::ColorSpace space;
    };

    nvrhi::IDevice *_device = nullptr;
    Image::ColorSpace _textureColorSpace = Image::ColorSpace::Srgb;

    // The device's answer to whether it samples BC formats: creating a BC texture
    // without the feature is invalid, so without it every channel is uncompressed.
    bool _textureCompressionSupported = true;

    // Textures that could not be read, decoded or compressed, and so are drawn as
    // the error pattern. Counted here rather than only warned about, so a load
    // that loses several reports one number; the upload half of the same story is
    // Texture::UploadFailureCount.
    std::uint32_t _failedTextures          = 0;
    std::uint32_t _reportedTextureFailures = 0;

    // Registered at Initialize(), by reserved id: `prim://` mesh factories and
    // solid-colour texture primitives (white / white-linear / flat-normal).
    std::unordered_map<Core::AssetId, std::function<Geometry::MeshData()>> _primitiveFactories;
    std::unordered_map<Core::AssetId, SolidColor>                          _texturePrimitives;

    // One shared vertex/index buffer every mesh sub-allocates a range from
    // (GPU-driven stage C). MeshBuffers hold ranges into this, not their own
    // buffers. Reset by Clear() (wholesale free).
    GeometryArena _arena;
    // Which arena ranges hold posed instances' vertices, and whose they are.
    SkinScratch _skinScratch;

    // Bindless material-texture table (GPU-driven stage D). Every resolved
    // Texture is written here once and keys materials by index. The handles are
    // created at Initialize and stay stable across Clear() (only _nextBindlessSlot
    // resets and the default textures re-register), so MeshPass binds them once.
    nvrhi::BindingLayoutHandle _bindlessLayout;
    nvrhi::DescriptorTableHandle _bindlessTable;
    uint32_t _nextBindlessSlot = 0;

    // Latches when the table fills so RegisterBindlessTexture warns once rather
    // than per texture. Reset by Clear() alongside _nextBindlessSlot.
    bool _bindlessTableFull = false;

    // Material table (GPU-driven stage D): row `Material::Id()` holds a material's
    // MaterialConstants. Fixed capacity (stable handle across Clear, so MeshPass
    // binds it once). Rows are written one at a time at build time, each at its own
    // offset (see WriteMaterialToTable) — never a whole-prefix re-upload, which
    // would race in-flight frames reading other rows and flicker the scene.
    Buffer _materialTable;

    // Which lent slots are taken, by their place above the cache's own.
    std::array<bool, kLentTextureSlots> _lentSlots{};

    // A material shown with a lent texture: by the base's row and the slot.
    struct ShownKey
    {
        uint32_t base = 0;
        uint32_t slot = 0;
        bool operator==(const ShownKey &) const = default;
    };
    struct ShownKeyHash
    {
        std::size_t operator()(const ShownKey &key) const
        {
            return (static_cast<std::size_t>(key.base) << 32u) ^ static_cast<std::size_t>(key.slot);
        }
    };
    std::unordered_map<ShownKey, Material, ShownKeyHash> _shownMaterials;

    // By pointer, so one handed out stays put as others are added. One for each
    // kind of placed model, so few enough to search in turn.
    std::vector<std::unique_ptr<Impostor>> _impostors;

    std::unordered_map<Core::AssetId, MeshBuffer>           _meshes;
    std::unordered_map<TextureKey, Texture, TextureKeyHash> _textures;
    std::unordered_map<Core::AssetId, Material>             _materials;

    // Each resident mesh's slot defaults, as it loaded (see SlotMaterial).
    std::unordered_map<Core::AssetId, std::vector<Core::AssetId>> _slotMaterials;

    // The id-0 fallback; rebuilt on Clear (its texture pointers would dangle).
    Material _fallbackMaterial;

    // Monotonic, process-lifetime mesh id, assigned to each MeshBuffer at upload.
    // NOT reset by Clear() (symmetric with _nextMaterialId): a re-resolved mesh
    // gets a fresh id, an old id is never reused — so the draw sort key stays
    // unambiguous across a level reload.
    uint32_t _nextMeshId = 1;

    // Next material-table slot to hand out. Dense and RESET by Clear() (unlike the
    // mesh id): a material's id is now its row in the material table, so ids must
    // stay compact and start over with each asset set. Starts at 1; id 0 is the
    // fallback material's row.
    uint32_t _nextMaterialId = 1;

    // Latches once the table fills so MintMaterialId warns a single time instead
    // of every subsequent material. Reset by Clear() alongside _nextMaterialId.
    bool _materialTableFull = false;

    // Meshes that failed to load (see ResolveMesh): warn once, and don't re-load a
    // broken asset every frame. Reset by Clear().
    std::unordered_set<Core::AssetId> _missingMeshWarned;
    // Materials the editor has authored live. Their resident material is newer than
    // the stored one, so an async load still in flight for one must not publish
    // over it. Reset by Clear() with everything else.
    std::unordered_set<Core::AssetId> _authoredMaterials;

    // Materials that failed to load: same rationale.
    std::unordered_set<Core::AssetId> _missingMaterialWarned;

    // --- Async loading (workers load; the main thread publishes) ----------------
    // AssetCache is only mutated on the main thread: worker jobs load through the
    // installed AssetSource and touch no cache state; their results publish back on
    // the main thread (`.Then(Pool::Main, …)`),
    // so no locks are needed. Non-owning; the app (Application) owns the job system
    // and outlives the cache.
    Core::JobSystem *_jobs = nullptr;

    // Bumped by Clear(). Every load captures the epoch at kick time; a publish
    // whose epoch no longer matches is dropped — that cancels in-flight loads from
    // a level that has since been unloaded (their decoded data is discarded and no
    // GPU resource is created). Atomic because the *worker* also reads it, to bail
    // before doing the expensive import when its epoch has already been superseded
    // (a queued-but-not-started stale load, common when the Load button is spammed);
    // the authoritative drop still happens in the main-thread continuation.
    std::atomic<uint64_t> _loadEpoch = 0;

    // Paths with a load job in flight — so a re-resolve while loading returns the
    // placeholder (null mesh / fallback material) without re-kicking, and
    // HasPendingLoads() knows work is outstanding. Cleared by Clear() (the epoch
    // bump makes the in-flight publishes no-ops).
    std::unordered_set<Core::AssetId> _meshLoading;
    std::unordered_set<Core::AssetId> _materialLoading;

    // --- In-flight load throttle (see SetMaxConcurrentLoads) --------------------
    // A load is *queued* the moment it is requested (its path enters
    // _meshLoading/_materialLoading so HasPendingLoads and the re-resolve loop see
    // it), but its worker job only starts once fewer than _maxConcurrentLoads are
    // already running. Excess loads wait in _pendingLoads and start as running ones
    // publish. Bounds concurrent CPU decode work so a big load can't saturate every
    // worker core and starve the main render thread (frame spikes).

    /// @brief One PBR channel's GPU texture, created and recorded on the decode
    /// worker (streaming P1), plus its source path for dedup at publish. `texture` is
    /// null for an empty or failed channel (the publish substitutes a prim:// default).
    /// Its pixels are uploaded when the bundle's `uploadList` executes on the main
    /// thread. Nested so OnMaterialLoaded can take a MaterialLoadBundle by value.
    struct RecordedChannel
    {
        nvrhi::TextureHandle texture;
        Core::AssetId id;

        /// The channel named a texture and it could not be decoded or compressed.
        /// Distinct from a null `texture` with a nil `id`, which is the
        /// ordinary case of a material that binds nothing to this channel: that
        /// one takes the neutral default, this one takes the error pattern.
        bool failed = false;
    };
    /// @brief A material load's result: parsed data, every channel's GPU texture
    /// (created + recorded on the worker), and the single closed command list that
    /// records all their uploads — executed once on the main thread at publish. The
    /// staging memcpys ran on the worker; the main thread only submits + adopts.
    struct MaterialLoadBundle
    {
        Geometry::MaterialData data;
        std::array<RecordedChannel, 5>   channels;
        nvrhi::CommandListHandle uploadList;              ///< closed; null if no channel decoded
        std::size_t decodedBytes = 0;                      ///< for the publish byte budget
    };

    /// @brief A finished mesh import whose geometry the worker has already copied
    /// into a GPU staging buffer (see MeshBuffer::StageMeshGeometry). `data` keeps
    /// the metadata (submesh/LOD/material tables, bounds) but its Vertices/Indices
    /// are released once staged, so the mesh's bytes are resident once, GPU-side,
    /// rather than twice. `staging` is null when the mesh had no geometry or
    /// staging failed — the publish then falls back to the direct upload path,
    /// which still has the CPU data because the release is conditional on success.
    struct MeshLoadBundle
    {
        Geometry::MeshData data;
        std::vector<Core::AssetId> slotMaterials;
        nvrhi::BufferHandle staging;
        GeometryArena::StagedLayout layout; ///< What staging holds, counted before the release.
    };

    /// @brief A load queued but not yet started — stored as data (not a thunk) so
    /// PumpLoadQueue dispatches it by kind. Only the fields for its kind are used.
    struct PendingLoad
    {
        bool isMaterial = false;
        Core::AssetId id;
        std::uint64_t epoch = 0;
        Geometry::MaterialData materialData;     ///< material only
        std::array<Core::AssetId, 5> channelIds; ///< material only
    };

    std::size_t _maxConcurrentLoads = 3;
    std::size_t _activeLoads        = 0;
    std::deque<PendingLoad> _pendingLoads;

    // --- Decoded-and-waiting publish queue (see PumpPublishes) ------------------
    // A finished decode's main-thread continuation is O(1): it drops here rather
    // than doing GPU work, so DrainMain never hitches on a burst of uploads. The
    // asset's path stays in _meshLoading/_materialLoading until PublishMesh/
    // PublishMaterial actually uploads it, so HasPendingLoads stays true (and a
    // re-resolve keeps returning the placeholder) until it is genuinely resident.

    /// @brief One decoded asset waiting for its GPU upload. Tagged by kind; only the
    /// fields for its kind are populated (mesh: `mesh`; material: `material`).
    struct PendingPublish
    {
        bool isMaterial = false;
        Core::AssetId id;
        std::uint64_t epoch    = 0;
        std::size_t byteSize = 0;        ///< decoded bytes, for the pump's byte budget
        MeshLoadBundle mesh;             ///< mesh only
        MaterialLoadBundle material;     ///< material only
    };
    std::deque<PendingPublish> _pendingPublishes;

    // One persistent command list all publishes record into, submitted once per
    // pump (P0). Reusing it reuses the upload manager's staging chunks — no
    // per-publish GPU allocation — and batches the whole frame's uploads into a
    // single submit. Created in Initialize (recreated by Clear to reclaim peak
    // staging). _uploadOpen tracks whether it is mid-recording within a pump; it is
    // always false between pumps (FlushUploads closes it), so Clear never races it.
    nvrhi::CommandListHandle _uploadList;
    bool _uploadOpen = false;

    // Worker-recorded material upload lists collected during a pump (streaming P1):
    // each material's channel textures are created + recorded on its decode worker
    // and handed back closed. FlushUploads submits these together with the shared
    // main-thread list in one executeCommandLists, then returns them to
    // _freeUploadLists (nvrhi keeps them + their textures alive until the GPU
    // retires the submit).
    std::vector<nvrhi::CommandListHandle> _uploadBatch;

    // --- Transient upload resource pool ----------------------------------------
    // Streaming creates GPU resources per asset: a command list to record a
    // material's texture uploads (P1) and a staging buffer for a mesh's geometry
    // (R1). Creating and destroying those per asset is not merely wasteful — the
    // destruction is not paid where it is caused. nvrhi releases a retired submit's
    // resources inside `runGarbageCollection()`, which the context calls at the end
    // of EVERY frame on the main thread, after the present. So a burst of streaming
    // allocations surfaces as a main-thread spike in an unrelated later frame
    // (measured at 10-30 ms). Pooling removes the churn: steady-state streaming
    // performs no GPU create/destroy, so there is nothing for GC to collect.
    //
    // Threading: workers acquire, the main thread releases; guarded by _poolMutex.
    // Command lists may be recycled the moment their batch is submitted — nvrhi
    // round-robins their internal command buffers and fences upload-chunk reuse
    // against the completed submission (vulkan-upload.cpp). Staging buffers may NOT:
    // a worker memcpys into them, so one must not be handed out again until the GPU
    // has finished copying out of it — hence the event-query gate below.
    std::mutex _poolMutex;
    std::vector<nvrhi::CommandListHandle> _freeUploadLists;
    std::vector<nvrhi::BufferHandle>      _freeStagingBuffers;

    /// @brief Staging buffers whose submit may still be executing, held with the
    /// query that tells us when it has retired.
    struct StagingInFlight
    {
        nvrhi::EventQueryHandle query;
        std::vector<nvrhi::BufferHandle> buffers;
        /// Links the frame that parked this batch to the later, unrelated frame
        /// that reclaims it — nothing else in the timeline connects the two.
        std::uint64_t chiaraFlowId = 0;
    };
    std::vector<StagingInFlight> _stagingInFlight;
    /// Staging buffers bound into the batch being assembled by the current pump;
    /// moved into _stagingInFlight under a fresh query when that batch is submitted.
    std::vector<nvrhi::BufferHandle> _batchStaging;
    /// Event queries reused by the gate above, so the gate itself doesn't churn.
    std::vector<nvrhi::EventQueryHandle> _freeEventQueries;

    /// @brief Borrow a recorded-into command list, creating one only if the pool is
    /// empty. Worker-callable.
    nvrhi::CommandListHandle AcquireUploadList();
    /// @brief Borrow a staging buffer of at least @p bytes, creating one only if no
    /// pooled buffer is large enough. Worker-callable.
    nvrhi::BufferHandle AcquireStagingBuffer(std::uint64_t bytes);
    /// @brief Return retired staging buffers to the free list. Main thread, per pump.
    void RecycleRetiredStaging();

    /// @brief Starts queued loads up to the concurrency cap. Called when a load is
    /// queued and again after each running load publishes. Main thread only.
    void PumpLoadQueue();
    /// @brief Wires up a mesh load job (worker) + its publish (OnMeshLoaded).
    void StartMeshLoad(Core::AssetId id, std::uint64_t epoch);
    /// @brief Wires up a material decode job (worker) + its publish (OnMaterialLoaded).
    void StartMaterialLoad(Core::AssetId id, Geometry::MaterialData data, std::array<Core::AssetId, 5> channelIds,
                           std::uint64_t epoch);
    /// @brief Main-thread continuation of a finished mesh load: free the load slot
    /// and enqueue a publish (O(1) — the GPU work is deferred to PumpPublishes).
    void OnMeshLoaded(Core::AssetId id, std::uint64_t epoch, std::expected<MeshLoadBundle, AssetLoadError> loaded);
    /// @brief Worker-thread body of a mesh load: load, then copy the geometry into
    /// a GPU staging buffer so the main-thread publish is a recorded copy rather than
    /// a memcpy proportional to the mesh. Touches no cache state (createBuffer and
    /// mapBuffer on a fresh buffer are free-threaded), so it is safe off the main thread.
    /// A load superseded before it ran returns an error without loading; its
    /// continuation drops it on the epoch before looking at the result.
    static std::expected<MeshLoadBundle, AssetLoadError> LoadAndStageMesh(AssetCache &cache, Core::AssetId id,
                                                                          std::uint64_t epoch,
                                                                          const std::atomic<std::uint64_t> &loadEpoch);
    /// @brief Main-thread continuation of a finished material decode: free the load
    /// slot and enqueue a publish (O(1) — the GPU work is deferred to PumpPublishes).
    void OnMaterialLoaded(Core::AssetId id, std::uint64_t epoch, MaterialLoadBundle bundle);
    /// @brief GPU-side publish of a decoded mesh (called from PumpPublishes under
    /// budget): upload into the arena via the shared list, then cache + assign an id.
    void PublishMesh(PendingPublish &publish);
    /// @brief GPU-side publish of a decoded material (from PumpPublishes): upload each
    /// channel's texture into the shared list, build the material, write its row.
    void PublishMaterial(PendingPublish &publish);

    /// @brief The shared upload command list, opened on demand (lazily on the first
    /// publish of a pump) so many uploads batch into it; returns it for recording.
    nvrhi::ICommandList *BeginUpload();
    /// @brief Close + submit the shared upload list once, if it was opened this pump.
    /// Reusing the one list across a pump reuses its staging chunks — no per-publish
    /// buffer allocation — and issues a single vkQueueSubmit for the whole batch.
    void FlushUploads();
    /// @brief Worker-thread body of a material load: decode every channel image
    /// sequentially (a nested parallel-for would defeat the concurrency cap), and for
    /// each, create its GPU texture and record its upload into one shared command list
    /// (the staging memcpy — the dominant main-thread cost — runs here on the worker;
    /// streaming P1). Touches no cache state (createTexture + command-list recording
    /// are free-threaded), so it is safe off the main thread. Returns the textures +
    /// the closed list; the main thread submits and adopts them at publish.
    /// @p cache is used only for its thread-safe upload-resource pool and device;
    /// no cache state is read or mutated.
    static MaterialLoadBundle DecodeAndRecordMaterialChannels(AssetCache &cache, Geometry::MaterialData data,
                                                              std::array<Core::AssetId, 5> channelIds,
                                                              std::uint64_t epoch,
                                                              const std::atomic<std::uint64_t> &loadEpoch);
};
} /* namespace Assisi::Render */
