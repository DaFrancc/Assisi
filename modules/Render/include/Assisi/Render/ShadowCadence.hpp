/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file ShadowCadence.hpp
/// @brief Which of the sun's cascades still hold the right depth, and which have
/// to be drawn again.
///
/// With a fixed sun, a still camera and a still scene, every cascade produces
/// bitwise-identical contents every frame. This is what stops that.
///
/// **Two layers per cascade**: the still casters' depth alone, and the slice
/// the shader reads, which is that depth with the moving casters drawn over it.
/// A still layer is kept while its fit has not moved, the sun has not turned
/// far enough to matter at its texel size, and no caster has joined or left it
/// — and a kept layer costs no gather, no cull, no instance build and no
/// upload, which is where the saving is. Objects moving about do not touch it:
/// when they stand somewhere new, the texels they covered are put back from it
/// and they are drawn again, and the shader never knows there are two.
///
/// **Slid over where only the camera moved.** Most of a map the camera has
/// outgrown is still right, so it is moved over and drawn only where it holds
/// nothing yet (see ShadowScroll.hpp). It is drawn whole when the sun has
/// turned, a caster joined or left it, its size changed, or the camera left most
/// of it. A map is always one frame's answer for all it covers: there is no
/// table of which pieces of it are good.
///
/// **One map a frame, where waiting is not wrong.** Walking, zooming and the
/// sun's own motion only ever leave a map covering too little or a little out of
/// date. Such maps are drawn one a frame, the one waiting longest first, and a
/// place its own map no longer holds is shadowed from the next coarser one
/// until then. A map with nothing right in it cannot wait, and neither can one
/// a caster joined or left, whose shadow would show twice or not at all: those
/// are drawn at once, however many there are.
///
/// **Iterate what changed, never what exists.** Invalidation walks the casters
/// that changed sides, and the moving layers the casters that move, against
/// the cascades — a handful against at most ten — and never every caster
/// against the cascades. A frame in which nothing moved does no work at all.
///
/// Which casters move, and when one changes sides, is ShadowCasterMobility's
/// answer, shared with the local-light atlas so the two can never disagree
/// about which layer an object is in.
///
/// Nothing here draws or allocates. ShadowPass owns the cascade array and draws
/// into it; this says which slices of it are worth drawing.

#include <array>
#include <cstdint>
#include <span>

#include <Assisi/Geometry/Bounds.hpp>
#include <Assisi/Math/Angles.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/ShadowCascades.hpp>
#include <Assisi/Render/ShadowScroll.hpp>
#include <Assisi/Render/ShadowSettings.hpp>

namespace Assisi::Render
{

/// @brief One frame, as the cadence needs to see it.
///
/// The candidate fit is passed separately, because it is the one input that is
/// compared field by field rather than merely read.
struct SunShadowCadenceFrame
{
    /// Counts frames, and only has to advance by one per frame and never wrap
    /// during a session. Drives the ages the panel reports.
    std::uint32_t frameIndex = 0;

    SunShadowCadenceSettings settings;

    /// The direction the sun's light travels this frame. Compared against the
    /// direction each kept cascade was drawn at, which says how far the shadows
    /// in it have moved since.
    glm::vec3 lightDirection{0.f, -1.f, 0.f};

    /// Casters drawn into the moving layers this frame, and where they stand
    /// (ShadowCasterMobility::Dynamic). They never touch a still layer, so
    /// their motion dirties nothing there: it only decides which moving layers
    /// have to be redrawn.
    std::span<const ShadowMover> dynamic;

    /// Casters that changed sides this frame, each with a sphere covering the
    /// pose a still layer holds it at and the pose it now takes. The one kind
    /// of motion a still layer has to answer to: a caster leaving it must be
    /// erased from it, and one joining must be drawn into it.
    std::span<const ShadowMover> invalidations;
};

/// @brief What the frame draws, and what it publishes to the shader.
struct SunShadowCadencePlan
{
    /// The fit this frame renders with **and samples with**. A kept cascade
    /// carries the fit it was drawn at rather than this frame's candidate: the
    /// depth in the slice was rasterized with that matrix, and sampling it with
    /// a newer one would slide every shadow by the difference.
    CascadeFit fit;

    /// Cascades whose still layer is drawn, ascending. Everything not named here
    /// keeps what it holds.
    std::array<std::uint32_t, kMaxSunShadowMaps> redraw{};

    /// How far each of @ref redraw slides over first, in its order, for those
    /// @ref scrolledMask names: they are drawn only where that uncovers them.
    /// The rest are cleared and drawn whole.
    std::array<ShadowScroll, kMaxSunShadowMaps> scrolls{};
    /// One bit per cascade, not per entry of @ref redraw.
    std::uint32_t scrolledMask = 0;

    /// Cascades whose movers are drawn again, ascending: the ones they covered
    /// last time put back from the still layer, and this frame's drawn over
    /// it. Includes a cascade whose movers have all gone, which is the put-back
    /// alone.
    std::array<std::uint32_t, kMaxSunShadowMaps> movingRedraw{};
    std::uint32_t redrawCount = 0;
    std::uint32_t movingRedrawCount = 0;

    /// Frames since each cascade's depth was drawn. Zero for one drawn this
    /// frame; a large number is a cascade that has been paying nothing for a
    /// long time, which is what this is for — and, on a cascade something is
    /// visibly walking through, the shape a missed invalidation takes on screen.
    std::array<std::uint32_t, kMaxSunShadowMaps> ageFrames{};

    /// @brief Whether cascade @p index is drawn this frame.
    [[nodiscard]] bool IsRedrawn(std::uint32_t index) const
    {
        for (std::uint32_t i = 0; i < redrawCount; ++i)
        {
            if (redraw[i] == index)
            {
                return true;
            }
        }
        return false;
    }

    /// @brief Whether cascade @p index is drawn this frame by sliding it over.
    [[nodiscard]] bool IsScrolled(std::uint32_t index) const { return (scrolledMask & (1u << index)) != 0u; }
};

/// @brief What one frame's planning came to, for the panel and the gates.
struct SunShadowCadenceStats
{
    /// Cascades drawn this frame, and cascades that kept what they held. On a
    /// still scene with a fixed sun the first is zero after the first frame,
    /// which is the reading the pay-for-what-you-place gate is taken from.
    std::uint32_t redrawn = 0;
    std::uint32_t kept = 0;

    /// How many of @ref redrawn were slid over rather than drawn whole.
    std::uint32_t scrolled = 0;

    /// Still layers a caster changing sides dirtied, as against ones the fit or
    /// the sun moved out from under. The two are different problems: motion is
    /// content and is answered by the scene, drift is the camera and the day
    /// cycle and is answered by the knob.
    std::uint32_t dirtiedByMotion = 0;

    /// Maps that should be drawn and were not, because another took the turn.
    std::uint32_t waiting = 0;

    /// Moving layers redrawn this frame, and ones whose movers stood where the
    /// last redraw drew them.
    std::uint32_t movingRedrawn = 0;
    std::uint32_t movingKept = 0;
};

/// @brief Which cascades hold usable depth, and what invalidates it.
class SunShadowCadence
{
public:
    SunShadowCadence() = default;

    /// @brief Decide what @p candidate's cascades need this frame.
    ///
    /// @p out.fit is what the frame must both draw with and hand the shader:
    /// kept cascades carry the fit their depth was drawn at, redrawn ones carry
    /// @p candidate's. A zoom map still waiting to be drawn for the first time
    /// carries a matrix that puts every place outside it.
    ///
    /// The movers and the casters changing sides are walked against the
    /// cascades and against nothing else, so this costs movers times cascades —
    /// never casters times cascades.
    ///
    /// Recording happens here: every layer named in @p out.redraw and
    /// @p out.movingRedraw is taken to have been drawn this frame, so the caller
    /// must draw all of them.
    void Plan(const SunShadowCadenceFrame &frame, const CascadeFit &candidate, SunShadowCadencePlan &out);

    /// @brief Forget every cascade, so the next Plan draws all of them.
    ///
    /// What a reallocation wants — the slices hold depth of a texture that no
    /// longer exists — and what a discontinuous jump wants: a time skip, a
    /// cutscene or a level load invalidates everything and pays one frame of
    /// today's cost, which is exactly where a spike is invisible.
    void Forget();

    /// @brief Measure everything kept from another place: what stood at a point
    /// stands at the point plus @p offset from now on.
    ///
    /// The depth in a map does not change with what it is measured from, so a
    /// camera crossing into another world cell keeps its shadows.
    void Shift(const glm::vec3 &offset);

    /// @brief What the last Plan() decided.
    [[nodiscard]] const SunShadowCadenceStats &Stats() const { return _stats; }

private:
    /// @brief One slice's depth: the fit it was drawn at, and when.
    struct Slice
    {
        ShadowCascade cascade;
        /// The direction the light travelled when this map was last drawn whole.
        glm::vec3 lightDirection{0.f, -1.f, 0.f};
        std::uint32_t drawFrame = 0;
        /// Frames in a row this map has been in the queue.
        std::uint32_t waited = 0;
        bool valid = false;
    };

    /// @brief How well a slice's depth answers what this frame asks of it.
    enum class Fitness : std::uint8_t
    {
        Current, ///< Right, with room to move in.
        Early,   ///< Right, and about to stop being.
        Late,    ///< Usable where it reaches, which is not far enough.
        Turned,  ///< Usable, and drawn for a sun that has moved on.
        Useless, ///< Nothing in it is right.
    };

    /// @brief The maps to draw this frame and the ones to queue, one bit each.
    struct Queue
    {
        /// Of either, the ones that hold something wrong, so nothing of them
        /// may be kept.
        std::uint32_t whole = 0;
        std::uint32_t now = 0;
        std::uint32_t late = 0;
        std::uint32_t early = 0;
    };

    [[nodiscard]] static Fitness Judge(const Slice &slice, const ShadowCascade &candidate, bool zoomMap,
                                       const glm::vec3 &lightDirection, float shadowStep);

    [[nodiscard]] Queue Sort(const SunShadowCadenceFrame &frame, const CascadeFit &candidate,
                             const glm::vec3 &lightDirection) const;

    /// @brief Move every map @p changed reaches to where it has to be drawn from.
    void Invalidate(std::span<const ShadowMover> changed, const CascadeFit &candidate, Queue &queue);

    /// @brief The bits of @p queue to draw this frame: all that cannot wait, or
    /// the one whose turn it is.
    [[nodiscard]] std::uint32_t TakeTurn(const Queue &queue, std::uint32_t count);

    /// @brief What the shader is told to read map @p index with.
    [[nodiscard]] ShadowCascade Published(const CascadeFit &candidate, std::uint32_t index) const;

    /// @brief Decide which maps have their movers drawn over them again.
    void PlanMovers(std::span<const ShadowMover> dynamic, SunShadowCadencePlan &out);

    std::array<Slice, kMaxSunShadowMaps> _slices{};

    /// Per cascade, the fingerprint (ShadowMoverSignature summed) of the movers
    /// drawn over its still depth, zero for none — which is also what a fresh
    /// still layer holds, since the slice it is copied into starts without any.
    std::array<std::uint64_t, kMaxSunShadowMaps> _movingSignature{};

    SunShadowCadenceStats _stats;
};

} // namespace Assisi::Render
