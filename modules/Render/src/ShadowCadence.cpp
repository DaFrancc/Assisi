/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/ShadowCadence.hpp>
#include <Assisi/Math/Float.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <optional>

namespace Assisi::Render
{
namespace
{
/// The light direction, normalised, with a degenerate one answered by straight
/// down rather than by a NaN that would take the whole comparison with it.
glm::vec3 SafeDirection(const glm::vec3 &direction)
{
    const float lengthSquared = glm::dot(direction, direction);
    if (!(lengthSquared > 0.f) || !Math::IsFinite(lengthSquared))
    {
        return glm::vec3{0.f, -1.f, 0.f};
    }
    return direction * (1.f / std::sqrt(lengthSquared));
}

/// Whether two fits cover the same stretch of view distance, exactly.
///
/// Exactly, never within a tolerance: the splits are recomputed from unchanged
/// inputs by the same arithmetic every frame, so any difference at all is a
/// changed clip range or setting the kept map was not fitted for.
bool SameSplits(const ShadowCascade &lhs, const ShadowCascade &rhs)
{
    return lhs.splitNearView == rhs.splitNearView && lhs.splitFarView == rhs.splitFarView;
}

/// Whether a sphere lies inside the box @p kept's map covers.
///
/// Tested in the kept map's own clip space, where its box is [-1, 1] across and
/// [0, 1] along the light. The projection is orthographic, so a sphere maps to
/// an axis-aligned box of the radius over the extent across, and the radius over
/// the depth range along.
bool Contains(const ShadowCascade &kept, const glm::vec3 &center, float radius)
{
    if (!(kept.extent > 0.f) || radius > kept.extent)
    {
        return false;
    }
    const glm::vec4 clip = kept.viewProjection * glm::vec4(center, 1.f);
    const float across = radius / kept.extent;
    const float along = radius / kept.depthRange;
    return std::abs(clip.x) + across <= 1.f && std::abs(clip.y) + across <= 1.f && clip.z - along >= 0.f &&
           clip.z + along <= 1.f;
}

/// The share of its margin a map has to have left. With less, it is drawn ahead
/// of need where nothing else wants the frame: enough that a runner's nearest
/// maps are ready in time, and little enough that a walk is not redrawn for
/// margin it never uses.
constexpr float kRoomLeft = 0.2f;

/// The step a shadow may take in a map too coarse to show a smaller one, in its
/// texels. The softest edge the filters leave is about this wide.
constexpr float kLeastStepTexels = 0.5f;

/// The lowest sun, as the sine of its height, that steps are kept small for.
/// Towards the horizon a shadow grows without end and no map could keep up.
constexpr float kLowestSunSine = 0.1f;

/// The furthest the sun may turn before a map is due, whatever its texels hide:
/// a hill far away throws its shadow much further than a tree does.
constexpr float kLongestTurn = 0.002f;

/// The furthest the sun may turn, in radians, before a map is no longer worth
/// waiting with: half the sun's own width in the sky, up to which an edge is
/// still inside the soft one a real shadow has. A day of ten minutes stays well
/// inside it with every map taking turns; one of seconds does not, and is drawn
/// whole every frame.
constexpr float kMostTurn = 0.0047f;

/// A zoom map this much larger than the view now needs is too coarse to keep.
constexpr float kTooCoarse = 1.4f;

/// Puts every place outside the map, for one that holds nothing yet.
const glm::mat4 kNowhere{glm::vec4{0.f}, glm::vec4{0.f}, glm::vec4{0.f}, glm::vec4{2.f, 2.f, 2.f, 1.f}};

constexpr std::uint32_t Bit(std::uint32_t index)
{
    return 1u << index;
}

/// How far the sun may turn from @p lightDirection before a shadow in a map with
/// texels @p texel wide has moved by @p shadowStep on flat ground.
float AllowedTurn(const glm::vec3 &lightDirection, float texel, float shadowStep)
{
    const float step = std::max(shadowStep, kLeastStepTexels * texel);
    // The tip of a shadow is the height over the tangent of the sun's away, and
    // the slope of that is one over the sine squared.
    const float sine = std::max(std::abs(lightDirection.y), kLowestSunSine);
    return std::min(step * sine * sine / kShadowStepCasterHeight, kLongestTurn);
}
} // namespace

SunShadowCadence::Fitness SunShadowCadence::Judge(const Slice &slice, const ShadowCascade &candidate, bool zoomMap,
                                                  const glm::vec3 &lightDirection, float shadowStep)
{
    // A zoom map's splits follow the field of view, so while a scope is raised
    // they change every frame; where it reaches is what counts for one.
    if (!slice.valid || (!zoomMap && !SameSplits(slice.cascade, candidate)))
    {
        return Fitness::Useless;
    }

    const float turn = Math::AngleBetween(slice.lightDirection, lightDirection);
    if (turn > kMostTurn)
    {
        return Fitness::Useless;
    }
    if (turn > AllowedTurn(lightDirection, slice.cascade.worldUnitsPerTexel, shadowStep))
    {
        return Fitness::Turned;
    }

    // The map covers its sphere with a margin (see kCascadePadding), so it stays
    // right for as long as the sphere the camera now needs is inside it. The
    // candidate's own snapped centre does not matter: the kept map is sampled
    // through its own matrix, on its own texel lattice.
    const bool coarse = zoomMap && slice.cascade.extent > candidate.extent * kTooCoarse;
    if (coarse || !Contains(slice.cascade, candidate.center, candidate.radius))
    {
        return Fitness::Late;
    }
    const float roomy = candidate.radius + (candidate.extent - candidate.radius) * kRoomLeft;
    return Contains(slice.cascade, candidate.center, roomy) ? Fitness::Current : Fitness::Early;
}

SunShadowCadence::Queue SunShadowCadence::Sort(const SunShadowCadenceFrame &frame, const CascadeFit &candidate,
                                               const glm::vec3 &lightDirection) const
{
    Queue queue;
    if (!frame.settings.enabled)
    {
        queue.now = ShadowViewBits(candidate.count);
        queue.whole = queue.now;
        return queue;
    }
    const std::uint32_t cascades = candidate.CascadeCount();
    for (std::uint32_t i = 0; i < candidate.count; ++i)
    {
        const bool zoomMap = i >= cascades;
        // The farthest cascade is what stands in for every other, so a place it
        // does not hold would have no shadow at all.
        const bool farthest = i + 1u == cascades;
        const bool covers = Contains(_slices[i].cascade, candidate.cascades[i].center, candidate.cascades[i].radius);
        switch (Judge(_slices[i], candidate.cascades[i], zoomMap, lightDirection, frame.settings.shadowStep))
        {
        case Fitness::Useless:
            // The cascades under a zoom map shadow all it would.
            (zoomMap ? queue.late : queue.now) |= Bit(i);
            queue.whole |= Bit(i);
            break;
        case Fitness::Turned:
            queue.whole |= Bit(i);
            (farthest && !covers ? queue.now : queue.late) |= Bit(i);
            break;
        case Fitness::Late:
            (farthest ? queue.now : queue.late) |= Bit(i);
            break;
        case Fitness::Early:
            queue.early |= Bit(i);
            break;
        case Fitness::Current:
            break;
        }
    }
    return queue;
}

void SunShadowCadence::Invalidate(std::span<const ShadowMover> changed, const CascadeFit &candidate, Queue &queue)
{
    // The volume a caster has to reach to matter to each slice — the slice's
    // own, not the candidate's, because a slice being kept is a slice whose
    // depth is what the caster would be missing from.
    std::array<Geometry::BoundingSphere, kMaxSunShadowMaps> volumes{};
    for (std::uint32_t i = 0; i < candidate.count; ++i)
    {
        volumes[i] = CascadeVolumeBounds(_slices[i].cascade);
    }

    // A caster changing sides is the only motion a still layer answers to. Its
    // sphere already covers both the pose the layer holds it at and the one it
    // takes, so a caster leaving the layer is erased from where it was, not
    // only drawn where it went.
    for (const ShadowMover &mover : changed)
    {
        for (std::uint32_t i = 0; i < candidate.count; ++i)
        {
            if (!_slices[i].valid || (queue.now & queue.whole & Bit(i)) != 0u ||
                !CasterReachesShadowedVolume(mover.worldSphere, volumes[i], _slices[i].lightDirection))
            {
                continue;
            }
            ++_stats.dirtiedByMotion;
            // What is wrong is inside the map, where sliding it over keeps it.
            queue.whole |= Bit(i);
            if (i < candidate.CascadeCount())
            {
                queue.now |= Bit(i);
                continue;
            }
            // A zoom map gives way to the cascades under it, which are drawn
            // this frame, and comes back when its turn does.
            const std::uint32_t waited = _slices[i].waited;
            _slices[i] = Slice{};
            _slices[i].waited = waited;
            _movingSignature[i] = 0;
            queue.late |= Bit(i);
        }
    }
}

std::uint32_t SunShadowCadence::TakeTurn(const Queue &queue, std::uint32_t count)
{
    std::uint32_t drawn = queue.now;
    for (const std::uint32_t waiting : {queue.late, queue.early})
    {
        if (drawn != 0u)
        {
            break;
        }
        std::uint32_t chosen = count;
        for (std::uint32_t i = 0; i < count; ++i)
        {
            if ((waiting & Bit(i)) != 0u && (chosen == count || _slices[i].waited > _slices[chosen].waited))
            {
                chosen = i;
            }
        }
        drawn = chosen < count ? Bit(chosen) : 0u;
    }
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const bool queued = ((queue.late | queue.early) & ~drawn & Bit(i)) != 0u;
        _slices[i].waited = queued ? _slices[i].waited + 1u : 0u;
    }
    _stats.waiting = static_cast<std::uint32_t>(std::popcount(queue.late & ~drawn));
    return drawn;
}

ShadowCascade SunShadowCadence::Published(const CascadeFit &candidate, std::uint32_t index) const
{
    const Slice &slice = _slices[index];
    if (index < candidate.CascadeCount())
    {
        return slice.cascade;
    }
    // Where a zoom map is read follows the view it is read for; what is in it
    // is still the depth it was drawn with.
    ShadowCascade published = slice.valid ? slice.cascade : candidate.cascades[index];
    published.viewProjection = slice.valid ? slice.cascade.viewProjection : kNowhere;
    published.splitNearView = candidate.cascades[index].splitNearView;
    published.splitFarView = candidate.cascades[index].splitFarView;
    return published;
}

void SunShadowCadence::Forget()
{
    _slices = {};
    _movingSignature = {};
    _stats = SunShadowCadenceStats{};
}

void SunShadowCadence::Shift(const glm::vec3 &offset)
{
    for (Slice &slice : _slices)
    {
        slice.cascade.center += offset;
        slice.cascade.viewProjection = glm::translate(slice.cascade.viewProjection, -offset);
    }
}

void SunShadowCadence::Plan(const SunShadowCadenceFrame &frame, const CascadeFit &candidate, SunShadowCadencePlan &out)
{
    _stats = SunShadowCadenceStats{};
    out = SunShadowCadencePlan{};
    if (candidate.count == 0)
    {
        // Nothing is fitted, so nothing holds depth worth keeping. Dropping the
        // slices here is what stops a cascade fitted before the sun went out
        // from being kept across the frames it was gone for.
        Forget();
        return;
    }
    out.fit.count = candidate.count;
    out.fit.zoomCount = candidate.zoomCount;

    // Nothing says what changed around a map while it was not asked for.
    for (std::uint32_t i = candidate.count; i < kMaxSunShadowMaps; ++i)
    {
        _slices[i] = Slice{};
        _movingSignature[i] = 0;
    }

    const glm::vec3 lightDirection = SafeDirection(frame.lightDirection);
    Queue queue = Sort(frame, candidate, lightDirection);
    Invalidate(frame.invalidations, candidate, queue);
    const std::uint32_t drawn = TakeTurn(queue, candidate.count);

    for (std::uint32_t i = 0; i < candidate.count; ++i)
    {
        if ((drawn & Bit(i)) != 0u)
        {
            const std::optional<ScrolledCascade> scrolled =
                (queue.whole & Bit(i)) != 0u ? std::nullopt : ScrollCascade(_slices[i].cascade, candidate.cascades[i]);
            if (scrolled)
            {
                // The light stays the one the map was first drawn under, which
                // is what its drift is measured from.
                _slices[i].cascade = scrolled->cascade;
                out.scrolls[out.redrawCount] = scrolled->scroll;
                out.scrolledMask |= Bit(i);
                ++_stats.scrolled;
            }
            else
            {
                _slices[i].cascade = candidate.cascades[i];
                _slices[i].lightDirection = lightDirection;
                _slices[i].valid = true;
            }
            _slices[i].drawFrame = frame.frameIndex;
            // The sampled slice is copied whole from the new still depth, which
            // carries no movers until they are drawn over it again.
            _movingSignature[i] = 0;
            out.redraw[out.redrawCount++] = i;
            ++_stats.redrawn;
        }
        else
        {
            ++_stats.kept;
        }
        out.fit.cascades[i] = Published(candidate, i);
        out.ageFrames[i] = _slices[i].valid ? frame.frameIndex - _slices[i].drawFrame : 0u;
        if (i < candidate.CascadeCount() &&
            !Contains(_slices[i].cascade, candidate.cascades[i].center, candidate.cascades[i].radius))
        {
            out.fit.partialMask |= Bit(i);
        }
    }

    PlanMovers(frame.dynamic, out);
}

void SunShadowCadence::PlanMovers(std::span<const ShadowMover> dynamic, SunShadowCadencePlan &out)
{
    const std::uint32_t count = out.fit.count;
    std::array<Geometry::BoundingSphere, kMaxSunShadowMaps> volumes{};
    for (std::uint32_t i = 0; i < count; ++i)
    {
        volumes[i] = CascadeVolumeBounds(_slices[i].cascade);
    }

    // Walked as movers times cascades, like the rest of this, and on a frame
    // they stand where they stood nothing is drawn.
    std::array<std::uint64_t, kMaxSunShadowMaps> signature{};
    for (const ShadowMover &mover : dynamic)
    {
        const std::uint64_t contribution = ShadowMoverSignature(mover);
        for (std::uint32_t i = 0; i < count; ++i)
        {
            if (CasterReachesShadowedVolume(mover.worldSphere, volumes[i], _slices[i].lightDirection))
            {
                signature[i] += contribution;
            }
        }
    }
    for (std::uint32_t i = 0; i < count; ++i)
    {
        // Zero to zero is a cascade nothing moves in and nothing did; anything
        // else changed what is drawn over the still depth — including every
        // mover leaving, whose texels still have to be put back.
        if (signature[i] != _movingSignature[i])
        {
            _movingSignature[i] = signature[i];
            out.movingRedraw[out.movingRedrawCount++] = i;
            ++_stats.movingRedrawn;
        }
        else if (signature[i] != 0u)
        {
            ++_stats.movingKept;
        }
    }
}

} // namespace Assisi::Render
