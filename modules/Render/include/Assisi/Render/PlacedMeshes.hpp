/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file PlacedMeshes.hpp
/// @brief Many copies of a few meshes from placement lists: what the graphics
/// card is told about them once, and what each view of them asks it to draw.
///
/// Nothing here touches the graphics card; PlacedMeshRenderer does.

#include <Assisi/Core/Bitmask.hpp>
#include <Assisi/Geometry/Bounds.hpp>
#include <Assisi/Geometry/PlacementList.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/DrawItem.hpp>
#include <Assisi/Render/Frustum.hpp>
#include <Assisi/Render/MeshCuller.hpp>
#include <Assisi/Render/Sway.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Assisi::Render
{
class MeshBuffer;
struct Impostor;

/// @brief What the copies of one kind are drawn as.
struct PlacedModel
{
    /// Each of the mesh's slots as CullMaterialFor packs it.
    std::vector<uint32_t> materials;
    /// Null draws nothing.
    const MeshBuffer *mesh = nullptr;
    /// What copies small on screen are drawn as instead, or null for the mesh's
    /// own levels all the way out.
    const Impostor *impostor = nullptr;
    /// Multiplies how far the wind moves the copies, where the mesh says how.
    float sway = 1.f;
    bool castsShadows = true;
};

/// @brief One placement list, where it stands and what its kinds are.
struct PlacedBody
{
    /// Where the list's origin is in the world.
    glm::dvec3 origin{0.0};
    std::shared_ptr<const Geometry::PlacementList> list;
    /// One for each of the list's kinds, in its order.
    std::vector<PlacedModel> models;
    /// The numbers of the placements not drawn, in any order. Read only during
    /// the frame it was gathered for.
    std::span<const uint32_t> hidden{};
};

/// @brief GpuPlacedView::namedLevel when each copy's size decides its level.
/// Must match placed_cull.comp's MEASURE_LEVEL.
inline constexpr uint32_t kMeasurePlacedLevel = 0xFFFFFFFFu;

/// @brief How a frame picks each copy's detail level: by its size as the camera
/// sees it, in the shadow maps too.
struct PlacedDetail
{
    /// Where the camera is in the world.
    glm::dvec3 eye{0.0};
    /// Tangent of half its vertical field of view.
    float tanHalfFovY = 0.f;
    /// Multiplies the measured size before it meets a level's threshold.
    float lodBias = 1.f;
    /// How far above the least size of a level a copy starts to fade to the next
    /// on screen, as a share of that size.
    float fadeStretch = 0.f;
    /// The level every copy draws at, or kMeasurePlacedLevel.
    uint32_t namedLevel = kMeasurePlacedLevel;
    /// Whether a copy small in a sun shadow map, or one with cutout leaves, is
    /// drawn into it a level coarser.
    bool coarserInShadow = true;
};

/// @brief Every placement list a frame draws.
struct PlacedFrame
{
    std::vector<PlacedBody> bodies;
    PlacedDetail detail;
    /// The wind the camera sees the copies in, measured from detail.eye.
    SwayView sway;
};

/// @brief The most placements in one GpuPlacedRun: the threads of one
/// workgroup. Must match placed_cull.comp's local_size_x.
inline constexpr uint32_t kPlacedRunLength = 64u;

/// @brief One placement. Must match placed_cull.comp's Placement.
struct GpuPlacement
{
    /// From the corner of its square, so it stays precise far from the origin.
    glm::vec3 position{0.f};
    float size = 1.f;
    /// The quaternion's x and y, then its z and w, as signed 16-bit fractions.
    glm::uvec2 rotation{0u};
    uint32_t kind = 0u;
    uint32_t hidden = 0u;
};
static_assert(sizeof(GpuPlacement) == 32, "GpuPlacement must match placed_cull.comp's std430 Placement.");

/// @brief What is so of a kind. Must match placed_cull.comp's KIND_ constants.
enum class PlacedKindTrait : uint32_t
{
    CastsShadows,
    Cutout,   ///< A submesh has holes, as leaves do.
    Impostor, ///< One more level follows its own, a flat card.
    Count_,
};

/// @brief One kind of one list. Must match placed_cull.comp's Kind.
struct GpuPlacedKind
{
    glm::vec4 sphere{0.f}; ///< xyz = centre, w = radius.
    glm::vec4 aabbMin{0.f};
    glm::vec4 aabbMax{0.f}; ///< w = PlacedModel::sway, or 0 for a mesh with no wind data.
    uint32_t firstLevel = 0u;
    uint32_t levelCount = 0u; ///< The mesh's own; 0 for a kind that draws nothing.
    Core::Bitmask<PlacedKindTrait> traits{};
    uint32_t windOffset = 0u; ///< InstanceSway's.
};
static_assert(sizeof(GpuPlacedKind) == 64, "GpuPlacedKind must match placed_cull.comp's std430 Kind.");

/// @brief One detail level of a kind. Must match placed_cull.comp's Level.
struct GpuPlacedLevel
{
    uint32_t firstBatch = 0u;
    uint32_t batchCount = 0u;
    float screenSizeThreshold = 0.f;
    uint32_t _pad0 = 0u;
};
static_assert(sizeof(GpuPlacedLevel) == 16, "GpuPlacedLevel must match placed_cull.comp's std430 Level.");

/// @brief One submesh of a level, with the draw command its copies join. Must
/// match placed_cull.comp's Batch.
struct GpuPlacedBatch
{
    uint32_t command = 0u; ///< From the first of its view's commands.
    /// The same, for a copy fading between this level and another.
    uint32_t fadingCommand = 0u;
    uint32_t material = 0u;
};
static_assert(sizeof(GpuPlacedBatch) == 12, "GpuPlacedBatch must match placed_cull.comp's std430 Batch.");

/// @brief One view the copies are drawn into. Must match placed_cull.comp's View.
struct GpuPlacedView
{
    std::array<glm::vec4, 6> planes{};
    glm::vec4 eye{0.f}; ///< xyz = what sizes are measured from, w = tan(fovY / 2).
    /// x = bias, y = the width of a sun shadow view or 0, z = PlacedView's
    /// impostorsUnder, w = its fadeStretch.
    glm::vec4 lod{0.f};
    uint32_t firstCommand = 0u;
    uint32_t namedLevel = kMeasurePlacedLevel;
    uint32_t castersOnly = 0u;
    uint32_t _pad0 = 0u;
    glm::vec4 kept{0.f}; ///< x = PlacedView's cameraMoves, y = its readFrom.
    GustConstants gusts;
    glm::vec4 sway{0.f}; ///< x = SwayView::radius.
};
static_assert(sizeof(GpuPlacedView) == 224, "GpuPlacedView must match placed_cull.comp's std430 View.");

/// @brief Up to kPlacedRunLength placements of one square, for one view: one
/// workgroup's work. Must match placed_cull.comp's Run.
struct GpuPlacedRun
{
    glm::vec3 corner{0.f}; ///< The square's, from the view's origin.
    uint32_t firstPlacement = 0u;
    uint32_t placementCount = 0u;
    uint32_t view = 0u;
    uint32_t _pad0 = 0u;
    uint32_t _pad1 = 0u;
};
static_assert(sizeof(GpuPlacedRun) == 32, "GpuPlacedRun must match placed_cull.comp's std430 Run.");

/// @brief A placement that was hidden or shown.
struct PlacedToggle
{
    uint32_t body = 0u;
    /// Into PlacedTables::Placements().
    uint32_t placement = 0u;
};

/// @brief What the graphics card holds about a frame's lists. Built when a list
/// or a model changes, and otherwise left alone.
class PlacedTables
{
  public:
    /// @brief A square of placements, for skipping them together.
    struct Square
    {
        /// Around every copy in it, from its corner.
        Geometry::Aabb box;
        /// From the list's origin.
        glm::vec2 corner{0.f};
        uint32_t body = 0u;
        uint32_t firstPlacement = 0u;
        uint32_t placementCount = 0u;
        uint32_t firstKindCount = 0u;
        uint32_t kindCounts = 0u;
    };

    /// @brief The placements of one kind in a square.
    struct KindCount
    {
        uint32_t kind = 0u;
        uint32_t count = 0u;
        /// The radii of the smallest copy and the largest.
        float smallest = 0.f;
        float largest = 0.f;
    };

    /// @brief Which copies a draw command is for.
    enum class DrawnCopies : uint32_t
    {
        Whole,  ///< Those at one detail level. Solid, so no pixel of it is tested.
        Fading, ///< Those fading, whose dots are cut as a cutout's holes are.
        Both,   ///< A cutout's or an impostor's, whose pixels are tested anyway.
    };

    /// @brief A draw command before any view asks for it.
    struct Draw
    {
        GpuDrawArgs args;
        /// Into Levels() and Batches().
        uint32_t level = 0u;
        uint32_t batch = 0u;
        /// The MeshPipeline it draws through, or kImpostorBlock.
        uint32_t block = 0u;
        DrawnCopies copies = DrawnCopies::Whole;
    };

    /// @brief Draw::block for an impostor's card, after every MeshPipeline's.
    static constexpr uint32_t kImpostorBlock = kMeshPipelineCount;

    /// @brief Whether these are the tables of @p frame's lists and models. Where
    /// the lists stand and what is hidden are not part of the tables' identity.
    [[nodiscard]] bool Describe(const PlacedFrame &frame) const;

    /// @brief Start over from @p frame, its hidden placements included.
    void Build(const PlacedFrame &frame);

    /// @brief Take what @p frame hides, and list each placement that changed.
    /// Valid until the next call. A number no placement has is ignored.
    /// @pre Describe(frame).
    std::span<const PlacedToggle> UpdateHidden(const PlacedFrame &frame);

    /// @brief Around the copy @p toggle names, from its list's origin.
    [[nodiscard]] Geometry::BoundingSphere BoundsOf(const PlacedToggle &toggle) const;

    [[nodiscard]] std::span<const GpuPlacement> Placements() const { return _placements; }
    [[nodiscard]] std::span<const GpuPlacedKind> Kinds() const { return _kinds; }
    [[nodiscard]] std::span<const GpuPlacedLevel> Levels() const { return _levels; }
    [[nodiscard]] std::span<const GpuPlacedBatch> Batches() const { return _batches; }
    [[nodiscard]] std::span<const Square> Squares() const { return _squares; }
    [[nodiscard]] std::span<const KindCount> KindCounts() const { return _kindCounts; }
    /// @brief One view's draw commands, in MeshPipeline order and then the
    /// impostors'.
    [[nodiscard]] std::span<const Draw> Draws() const { return _draws; }
    /// @brief How many of Draws() each MeshPipeline has.
    [[nodiscard]] const std::array<uint32_t, kMeshPipelineCount> &DrawCounts() const { return _drawCounts; }
    [[nodiscard]] uint32_t ImpostorDraws() const { return _impostorDraws; }

  private:
    /// What a kind was built from, to notice when it changes.
    struct ModelKey
    {
        std::vector<uint32_t> materials;
        uint32_t mesh = 0u;
        uint32_t vertexBase = 0u;
        uint32_t indexBase = 0u;
        /// Its card's mesh id, or 0 without one.
        uint32_t impostor = 0u;
        uint32_t windBase = 0u;
        float sway = 0.f;
        bool drawn = false;
        bool castsShadows = false;

        friend bool operator==(const ModelKey &, const ModelKey &) = default;
    };

    struct Body
    {
        std::shared_ptr<const Geometry::PlacementList> list;
        std::vector<ModelKey> models;
        std::vector<uint32_t> hidden;
        uint32_t firstPlacement = 0u;
        uint32_t firstKind = 0u;
    };

    [[nodiscard]] static ModelKey KeyOf(const PlacedModel &model);
    void AddKind(const PlacedModel &model);
    void AddImpostor(const Impostor &impostor);
    void AddPlacements(const Body &body, uint32_t bodyIndex);
    void AddSquare(const Body &body, uint32_t bodyIndex, const Geometry::PlacementSquare &square);
    void OrderDraws();
    /// The placement @p number of body @p bodyIndex, or null when it has none.
    [[nodiscard]] GpuPlacement *Find(uint32_t bodyIndex, uint32_t number);
    void Toggle(uint32_t bodyIndex, GpuPlacement &placement, bool hidden);

    std::vector<Body> _bodies;
    std::vector<GpuPlacement> _placements;
    std::vector<GpuPlacedKind> _kinds;
    std::vector<GpuPlacedLevel> _levels;
    std::vector<GpuPlacedBatch> _batches;
    std::vector<Square> _squares;
    std::vector<KindCount> _kindCounts;
    std::vector<Draw> _draws;
    std::vector<PlacedToggle> _toggled;
    std::array<uint32_t, kMeshPipelineCount> _drawCounts{};
    uint32_t _impostorDraws = 0u;
};

/// @brief One view to draw the copies into.
struct PlacedView
{
    /// What the frustum and the eye are measured from, in the world.
    glm::dvec3 origin{0.0};
    /// A default one, whose planes are all zero, leaves nothing out.
    Frustum frustum;
    /// Where the camera is: a copy's level comes from its size as seen there,
    /// in a shadow view too.
    glm::vec3 eye{0.f};
    /// Tangent of half the camera's vertical field of view.
    float tanHalfFovY = 0.f;
    /// A sun shadow view's copies stay in its map at the level they are drawn at
    /// while the camera comes closer, so they are drawn at the level they will
    /// need: each as if this many metres nearer the eye...
    float cameraMoves = 0.f;
    /// ...but no nearer than this, which is as near as the map is read.
    float readFrom = 0.f;
    float lodBias = 1.f;
    /// Metres across a sun shadow view whose copies may be drawn a level
    /// coarser; zero for any other view.
    float shadowExtent = 0.f;
    /// Copies smaller than this share of the screen's height are drawn as their
    /// impostors, where they have them; zero for a view that shows none. The
    /// measure is the camera's in every view, so a tree and its shadow change
    /// together.
    float impostorsUnder = 0.f;
    /// How far above the least size of a level a copy starts to fade to the next,
    /// as a share of that size, or zero to change in one step.
    float fadeStretch = 0.f;
    /// The level every copy draws at, or kMeasurePlacedLevel.
    uint32_t namedLevel = kMeasurePlacedLevel;
    /// Whether only kinds that cast shadows are drawn.
    bool castersOnly = false;
    /// The wind its copies move in, or null for a view they stand still in.
    const SwayView *sway = nullptr;
};

/// @brief The work of drawing a set of views, as the cull shader reads it.
struct PlacedPlan
{
    std::vector<GpuPlacedRun> runs;
    std::vector<GpuPlacedView> views;
    /// PlacedTables::Draws() once for each view, each with room for every copy
    /// that could join it.
    std::vector<GpuDrawArgs> commands;
    /// Room for this many instance records.
    uint32_t instances = 0u;
    /// Scratch: how many copies could land on each level in one view.
    std::vector<uint32_t> levelTotals;
    /// Scratch: and how many of them could be fading.
    std::vector<uint32_t> fadingTotals;
};

/// @brief Fill @p plan with the squares of @p tables each of @p views reaches.
/// @pre tables.Describe(frame).
void PlanPlacedViews(const PlacedTables &tables, const PlacedFrame &frame, std::span<const PlacedView> views,
                     PlacedPlan &plan);

} // namespace Assisi::Render
