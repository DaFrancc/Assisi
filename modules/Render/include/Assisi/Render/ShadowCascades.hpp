/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file ShadowCascades.hpp
/// @brief Where the sun's cascades sit: the split scheme, the slice fit, and
/// the texel snap that keeps their edges still.
///
/// All of it is scalar CPU math with no device in it, which is the point — a
/// cascade that swims under rotation or crawls under translation is the loudest
/// artifact in the whole feature, and the arithmetic that prevents it is
/// checkable without rendering anything.
///
/// Two invariants carry that:
///
///   * A cascade covers a **sphere around the camera**, out to the distance it
///     ends at. Turning the camera therefore changes nothing: not how much world
///     one texel covers, and not whether the map still covers what is seen. In
///     an ordinary view it is also no coarser than a map fitted to the slice
///     ahead, whose far corners are further from its middle than from the
///     camera.
///   * The sphere's centre is **snapped** to the cascade's own texel lattice in
///     light space before the matrices are built. Without it, a translation of
///     half a texel resamples every edge in the map and the shadow crawls.
///
/// A zoomed-in view sees a sliver of those spheres, where maps fitted to the
/// sliver are several times sharper. While they are, two are added over the far
/// part of the view, and the cascades stay under them.

#include <array>
#include <cstdint>
#include <span>

#include <Assisi/Geometry/Bounds.hpp>
#include <Assisi/Math/GLM.hpp>
#include <Assisi/Render/ShadowSettings.hpp>

namespace Assisi::Render
{

/// @brief One caster that moved this frame: who it is and where it now stands.
///
/// The identity is opaque — the caller packs whatever is stable for it, and the
/// scene packs an entity. Deliberately not a pointer or an index into a frame's
/// caster span: those are re-derived every frame, and everything that keeps a
/// shadow map across frames has to recognise a caster over the frames in which
/// it was not gathered at all.
///
/// Both halves of the shadow system take their invalidation input as a span of
/// these, which is what "walk the entities that moved, never all the casters"
/// looks like at a call site.
struct ShadowMover
{
    std::uint64_t casterId = 0;
    Geometry::BoundingSphere worldSphere;

    /// A hash of the pose it is drawn at, its whole world matrix. The sphere
    /// alone cannot say a caster turned: one spinning about its centre keeps
    /// the same sphere every frame while its depth changes under it.
    std::uint64_t poseHash = 0;
};

/// @brief One mover's contribution to the fingerprint of a layer it is drawn
/// into: which caster, and exactly where and how it stands.
///
/// A layer's fingerprint is the sum of these over its movers, so it does not
/// depend on the order they arrive in — the mobility table hands them over in
/// hash-map order, which changes whenever the map rehashes. An unchanged sum is
/// a layer whose redraw would put back the depth it already holds.
[[nodiscard]] std::uint64_t ShadowMoverSignature(const ShadowMover &mover);

/// @brief The ShadowMover::poseHash of a caster drawn at @p world.
[[nodiscard]] std::uint64_t ShadowPoseHash(const glm::mat4 &world);

/// @brief The ShadowMover::poseHash of a caster drawn at @p world whose own
///        shape is @p shapeHash — a skinned mesh, whose pose changes its shadow
///        where its transform stays put.
[[nodiscard]] std::uint64_t ShadowPoseHash(const glm::mat4 &world, std::uint64_t shapeHash);

/// @brief How much larger than its slice's sphere a cascade's map is, as a
/// fraction of the radius.
///
/// A map exactly the sphere's size has to be redrawn whenever the camera
/// crosses a texel, which a moving camera does nearly every frame. With a
/// margin the map stays put until the sphere leaves it: at a tenth of the
/// radius, a camera moving 4 cm a frame keeps the nearest cascade for about
/// five frames and the farthest for well over a hundred.
///
/// The cost is texels a tenth larger, and that is what bounds it: Ultra's
/// cascade seams are held to about a pixel at the gate resolution, and a
/// quarter of the radius breaks that where a tenth does not.
inline constexpr float kCascadePadding = 0.1f;

/// @brief The same margin for a zoom map, which turning the camera does move.
/// A narrow view's sphere is mostly its length, so at three tenths of the radius
/// a scope can swing over seven degrees each way before a redraw, for texels a
/// fifth larger than the smaller margin would give.
inline constexpr float kZoomPadding = 0.3f;

/// @brief How much deeper a map is than it is wide.
///
/// The box reaches as far past its middle down-light as it does across, and the
/// rest of its depth lies toward the sun. A caster past the near side is
/// flattened onto it and its real depth is lost, which leaves nothing to move
/// when the map is slid over (see ShadowScroll.hpp). The nearest map is only a
/// few metres wide, so without the extra depth every tree crown over the camera
/// would be such a caster.
///
/// The same for every map, so a texel of depth is the same share of the range in
/// all of them. What bounds it is the 16-bit format: at 8 and 4096 texels, one
/// step of it is half a texel of depth, about what the bias absorbs.
///
/// Must match sun_shadows.glsl's kSunDepthPerWidth.
inline constexpr float kSunDepthPerWidth = 8.f;

/// @brief How many times finer than the farthest cascade the zoom maps have to
/// be before they are used, and below which they are dropped again. Apart, so a
/// view resting between the two does not switch back and forth.
inline constexpr float kZoomGainOn = 1.5f;
inline constexpr float kZoomGainOff = 1.35f;

/// @brief The furthest a zoom alone extends the sun's shadows, in world units.
/// Past it the zoom maps grow coarse enough to lose what the zoom gained.
inline constexpr float kMaxZoomReach = 350.f;

/// @brief One fitted cascade: the matrix the depth pass draws with, and the
/// scalars the mesh shader needs to sample and bias it.
struct ShadowCascade
{
    /// World space to this cascade's clip space. What the depth pass renders
    /// with and what the mesh shader looks up with.
    glm::mat4 viewProjection{1.f};

    /// The sphere the map has to hold: for a cascade, everything as near the
    /// camera as its far split; for a zoom map, its stretch of the view. The
    /// centre is snapped and moves in whole texels.
    glm::vec3 center{0.f};
    float radius = 0.f;

    /// Half the width of the box the map covers, and how far it reaches past its
    /// centre down-light: the radius padded by kCascadePadding or kZoomPadding.
    /// The margin is what lets the map be kept while the camera moves, until the
    /// sphere leaves the box.
    float extent = 0.f;

    /// Distances from the camera this map is read between. The mesh shader
    /// selects on `splitFarView`, and fades into the next map over the end of
    /// the range.
    float splitNearView = 0.f;
    float splitFarView = 0.f;

    /// World units one texel spans. Every bias scales by this, which is what
    /// lets one bias setting hold across cascades whose texels differ by an
    /// order of magnitude.
    float worldUnitsPerTexel = 0.f;

    /// Depth the ortho box spans, in world units: its width times
    /// kSunDepthPerWidth. A world-space bias divided by this is the same bias in
    /// the [0, 1] depth the shader compares.
    float depthRange = 0.f;
};

/// @brief The fitted set: the cascades, nearest first, then the zoom maps,
/// nearest first. `count` is all of them, and zero when shadows are off or the
/// camera's depth range is degenerate, and the pass draws nothing.
struct CascadeFit
{
    std::array<ShadowCascade, kMaxSunShadowMaps> cascades{};
    std::uint32_t count = 0;
    /// How many of `count` are zoom maps.
    std::uint32_t zoomCount = 0;
    /// Cascades that no longer hold all of what they are read for, one bit
    /// each: the shader checks before reading one, and takes the next that
    /// holds the place. Always checked for a zoom map.
    std::uint32_t partialMask = 0;

    [[nodiscard]] std::uint32_t CascadeCount() const { return count - zoomCount; }
};

/// @brief What FitCascades needs to know about the camera, the sun and the scene.
struct CascadeFitParams
{
    /// World to camera view. Only its inverse is used, to place the slices.
    glm::mat4 cameraView{1.f};
    /// tan(fovY / 2) and width/height of the camera's projection. Taken as
    /// scalars rather than a matrix because the slice fit is analytic in them.
    float tanHalfFovY = 0.f;
    float aspectRatio = 1.f;

    float nearZ = 0.1f;
    float farZ = 200.f;

    /// The direction the light travels (not the direction toward it).
    glm::vec3 lightDirection{0.f, -1.f, 0.f};

    SunShadowSettings settings;

    /// Whether the last frame had zoom maps, which keeps them down to
    /// kZoomGainOff instead of kZoomGainOn.
    bool zoomed = false;
};

/// @brief How far the sun's shadows reach in a view of @p tanHalfFovY.
///
/// The shadow distance times the zoom, because something four times as large on
/// screen shows its missing shadow like something four times as near. Never past
/// kMaxZoomReach on the zoom's account, and never less than @p shadowDistance.
[[nodiscard]] float ZoomReach(float shadowDistance, float tanHalfFovY);

/// @brief View-space distance to split @p index of @p count, counting the near
/// plane as 0 and the far plane as `count`.
///
/// The practical scheme: a logarithmic split distributes texels evenly in
/// screen space but puts its first plane implausibly close, and a uniform one
/// wastes the near cascades entirely. @p lambda weights between them — 1 is
/// fully logarithmic, 0 fully uniform.
[[nodiscard]] float PracticalSplitDistance(float nearZ, float farZ, std::uint32_t index, std::uint32_t count,
                                           float lambda);

/// @brief The bounding sphere of the camera sub-frustum between two view-space
/// distances, in world space.
///
/// The radius is a function of the two distances and the field of view alone,
/// so it is invariant under every camera rotation and translation — which is
/// what makes a zoom map's world-per-texel constant and its edges still.
[[nodiscard]] Geometry::BoundingSphere FrustumSliceSphere(const glm::mat4 &inverseCameraView, float tanHalfFovY,
                                                          float aspectRatio, float nearView, float farView);

/// @brief World to light space, rotation only — the basis every cascade shares.
///
/// The light travels along light space's -Z, matching a camera, so an ortho
/// projection built against it needs no sign games. The up axis flips to +Z for
/// a near-vertical sun, where the usual +Y would be degenerate.
[[nodiscard]] glm::mat4 LightRotation(const glm::vec3 &lightDirection);

/// @brief @p center moved to the nearest texel corner of a lattice of
/// @p worldUnitsPerTexel, laid out in @p lightRotation's XY plane.
///
/// Idempotent by construction: snapping an already-snapped point returns it.
/// A zero or non-finite texel size returns @p center untouched, so a degenerate
/// cascade degrades to unsnapped rather than to NaN.
[[nodiscard]] glm::vec3 SnapToTexelGrid(const glm::vec3 &center, const glm::mat4 &lightRotation,
                                        float worldUnitsPerTexel);

/// @brief Fit every cascade for this frame, and the zoom maps where the view is
/// narrow enough for them to be worth drawing.
[[nodiscard]] CascadeFit FitCascades(const CascadeFitParams &params);

/// @brief The volume a caster has to reach to matter to @p cascade. Radius zero
/// for an unfitted one.
///
/// Bounds the light-space cube of half-extent `extent` around `center`, whose
/// circumscribed sphere is `extent * sqrt(3)`. That is the map's box without the
/// depth it adds toward the sun, and a caster up there is not lost: it is the
/// caster's shadow that is tested, swept down-light through the cube. Bounding
/// the cube rather than the sphere inside it is what makes a cull against this
/// strictly weaker than the frustum test the shadow draw list already applies,
/// so nothing that renders can be lost to it.
[[nodiscard]] Geometry::BoundingSphere CascadeVolumeBounds(const ShadowCascade &cascade);

/// @brief Every fitted cascade's volume, in cascade order, into @p out.
///
/// In cascade order because the order is the meaning: a caster's mask names its
/// views by index, and the index is the cascade's own.
///
/// @return how many were written — the smallest of the fit's count, @p out's
/// size, and kMaxSunShadowMaps.
[[nodiscard]] std::uint32_t CascadeVolumeBounds(const CascadeFit &fit, std::span<Geometry::BoundingSphere> out);

/// @brief How many views a caster's mask can name, one bit each.
///
/// A frame drawing more views than this classifies none of the ones past it:
/// they take every caster, which is what a per-view sweep did before there were
/// masks. Conservative rather than clever, because a bit that does not exist
/// cannot be read as "not a member" without dropping shadows.
inline constexpr std::uint32_t kShadowViewMaskBits = 32;

/// @brief The mask naming the first @p count views, every bit when @p count
/// reaches the mask's width — where a plain `(1u << count) - 1` would shift by
/// the whole width, which C++ leaves undefined.
[[nodiscard]] constexpr std::uint32_t ShadowViewBits(std::uint32_t count)
{
    return count >= kShadowViewMaskBits ? ~0u : (1u << count) - 1u;
}

/// @brief @p mask with its first @p count views dropped and the rest moved
/// down to start at bit zero — the mask as a list of views that begins after
/// them would number it. Empty when @p count is the whole width.
[[nodiscard]] constexpr std::uint32_t ShadowViewBitsAfter(std::uint32_t mask, std::uint32_t count)
{
    return count >= kShadowViewMaskBits ? 0u : mask >> count;
}

/// @brief Which of @p volumes @p caster can cast into, one bit per volume.
///
/// The whole of what a per-view sweep would decide, decided once where the
/// caster's sphere is already in hand. Bit i is `volumes[i]`; a zero answer is a
/// caster no view wants at all. Volumes past kShadowViewMaskBits are not
/// classified — they have no bit to be named by.
[[nodiscard]] std::uint32_t ShadowCasterViewMask(const Geometry::BoundingSphere &caster,
                                                 std::span<const Geometry::BoundingSphere> volumes,
                                                 const glm::vec3 &lightDirection);

/// @brief Whether @p caster can cast into @p volume, given a light travelling
/// along @p lightDirection.
///
/// The caster's sphere swept down-light is a semi-infinite capsule, and this is
/// that capsule against the volume: the distance from the volume's centre to the
/// ray `caster.center + t * lightDirection`, `t >= 0`, against the two radii
/// summed. One point-to-ray distance, no planes.
///
/// The sweep is what keeps a caster between the light and the volume, which the
/// depth pass draws by flattening it onto the near plane. Testing the caster's
/// sphere where it sits would reject exactly those, and the shadow of anything
/// overhead would vanish as the camera walked under it.
[[nodiscard]] bool CasterReachesShadowedVolume(const Geometry::BoundingSphere &caster,
                                               const Geometry::BoundingSphere &volume,
                                               const glm::vec3 &lightDirection);

/// @brief The constant depth bias for one cascade, in the [0, 1] depth the
/// shader compares against.
///
/// The setting is in texels, so this is what auto-scales it: a cascade with
/// metre-wide texels gets a metre-scale bias and a cascade with centimetre
/// texels gets a centimetre-scale one, from the same number.
[[nodiscard]] float CascadeDepthBiasNdc(const ShadowCascade &cascade, const SunShadowSettings &settings);

/// @brief Ceiling on the rasterizer's slope-scaled bias, in the [0, 1] depth the
/// shader compares against.
///
/// Slope scaling is unbounded: a polygon approaching edge-on to the light gains
/// depth per pixel without limit, and the bias with it, until the caster sits far
/// enough behind itself to let light under its own shadow. The clamp is what
/// makes that finite, and it is therefore the largest contact gap the caster side
/// can open — so it is quoted in texels, like every other bias here, rather than
/// as a raw fraction of the depth range.
///
/// It needs no cascade because it does not vary by one. A cascade's texel is its
/// width over `resolution` and its depth range is kSunDepthPerWidth widths, so a
/// texel's worth of depth is the same share of the range in every cascade alike
/// — which is the identity that lets one bias setting hold across all of them.
///
/// Past this the sample side's normal offset is what carries the surface. That
/// hand-over is deliberate: the offset is bounded by the sine of the incidence
/// and so cannot run away, where slope scaling can.
[[nodiscard]] float SlopeBiasClampNdc(const SunShadowSettings &settings);

/// @brief Half-width of the PCF kernel, in tap steps.
///
/// The tap *count* is the filter's own business (the shader walks a grid or a
/// disk); this is how far out the outermost tap sits, which is what sets how
/// soft the edge reads.
[[nodiscard]] float FilterRadiusTaps(ShadowFilter filter);

/// @brief Half the penumbra an occluder one world unit away casts, which is the
/// tangent of the sun's angular radius.
///
/// The sun subtends about half a degree from the ground, so a metre of clearance
/// under an occluder softens its shadow edge by a little over four millimetres.
/// This is the figure that makes a shadow's softness a property of the scene
/// rather than of the map: an occluder near its receiver casts a sharp edge and
/// a distant one casts a broad edge, which is both what the eye expects and what
/// keeps a filter from reaching past the very occluder it is filtering.
///
/// A fragment tucked under an occluder is by definition close to it — the inside
/// of a box's ceiling is a hand's breadth from the wall beneath — so the width
/// this yields there is well under a millimetre, and a kernel that narrow has
/// nothing to reach past. That is the difference between narrowing a leak and
/// ending one.
inline constexpr float kSunPenumbraPerWorldUnit = 0.00463f;

/// @brief The widest the sun's penumbra may be, in world units.
///
/// A ceiling on the figure above, for the fragment whose blocker is far enough
/// that the honest penumbra would span more of the map than the map can spare —
/// and for the lit side of an edge, where there is no blocker in front to
/// measure and so no distance to derive a width from.
///
/// A cascade's texel is a different size in every cascade — an order of
/// magnitude across a frame — so a kernel quoted in texels has a reach in metres
/// that grows with the cascade it lands in. Past a point that reach exceeds the
/// thickness of ordinary geometry, and the outer taps stop filtering the
/// occluder and start reading past it: light arrives inside a closed box because
/// the filter is wider than the box's walls.
///
/// Five centimetres is the sun's own penumbra behind an occluder a few metres
/// away, which is the physical figure this is standing in for, and it is thinner
/// than anything a level is likely to be built from.
///
/// A far cascade capped by this filters inside a single texel, so its shadows
/// harden rather than leak. That is the right way round: an edge that aliases at
/// eighty metres is a worse picture, and light through a wall is a wrong one.
///
/// This is the head-on figure. The band a kernel produces lies on the surface
/// being shaded, and a surface the light grazes is crossed by a map that barely
/// moves — so a map-space reach of r covers r / NdotL of it. The shader divides
/// this allowance by the incidence for that reason, which is the same cap
/// expressed where it is seen rather than where it is sampled. Bounding only the
/// map-space reach leaves that magnification unbounded, and a band on a grazing
/// wall then narrows with every reduction without ever closing.
inline constexpr float kMaxPenumbraWorld = 0.05f;

/// @brief UV distance between adjacent PCF taps, for one cascade.
///
/// A texel of the map, except where a texel's worth of kernel would reach
/// further into the world than kMaxPenumbraWorld — there the step goes
/// sub-texel, and the taps crowd inside one texel rather than spreading past
/// what they are meant to be filtering.
///
/// The head-on step. The shader narrows it further by the light's incidence on
/// the surface it is shading, which this cannot know; what is quoted here is the
/// widest that surface will ever ask for.
[[nodiscard]] float CascadeFilterTapStepUv(const ShadowCascade &cascade, const SunShadowSettings &settings);

/// @brief UV distance between adjacent PCF taps.
///
/// One texel of the map, always — so the kernel's world footprint halves every
/// time the resolution doubles.
///
/// This was once quoted against a fixed reference resolution instead, to keep a
/// tier that raised the resolution from also narrowing the penumbra and coming
/// out looking harder than the tier below it. The cost of that was a kernel
/// spanning several real texels, and a footprint has a reach in metres: where it
/// exceeds the thickness of a wall, the outer taps fall past the caster's
/// silhouette onto whatever the map holds beyond it, and vote lit. Light then
/// reaches the inside of a closed box, at every resolution, because the
/// footprint was the one thing resolution did not shrink.
///
/// A shadow that hardens as the map grows is a shadow resolving what is there.
/// Softness that has to be bought with a wider footprint is bought from the
/// occluders it reads through.
[[nodiscard]] float FilterTapStepUv(const SunShadowSettings &settings);

/// @brief The size of one of the map's texels, in UV.
///
/// Not the same as FilterTapStepUv, which is quoted against a fixed reference
/// resolution and so stops shrinking once the map passes it. This is the real
/// texel, which is what a tap's four texels are counted in.
[[nodiscard]] float ShadowTexelSizeUv(const SunShadowSettings &settings);

/// @brief How many screen pixels one of this cascade's texels covers, for a
/// surface at @p viewDistance.
///
/// The criterion a seam is judged by. A cascade boundary is a step change in
/// texel size, and the step is only visible if the texels are big enough to see
/// in the first place: below about a pixel the shadow's resolution is set by the
/// display rather than by the map, and handing over to a coarser cascade there
/// changes nothing anyone can resolve. That is the same reasoning that puts a
/// mesh LOD switch where the detail it drops has fallen below a pixel.
///
/// @p screenHeight and @p tanHalfFovY describe the camera the shadow is being
/// judged on, so a figure quoted from this is only true at that resolution.
[[nodiscard]] float CascadeTexelScreenPixels(const ShadowCascade &cascade, float viewDistance, float screenHeight,
                                             float tanHalfFovY);

/// @brief Half-width of the shadow's penumbra in this cascade, in world units.
///
/// The kernel's reach plus the half-texel each tap's bilinear blend
/// covers, which is why the one-tap filter is still soft to a texel
/// rather than hard-edged. Reported so a tier's softness is a number rather
/// than an impression: a higher tier that comes out *narrower* here is the
/// defect this exists to catch.
[[nodiscard]] float CascadePenumbraWorld(const ShadowCascade &cascade, const SunShadowSettings &settings);

/// @brief How far a contact-hardened kernel reaches from its centre, in UV,
/// for a receiver whose blocker sits @p gapDepth in front of it.
///
/// @p gapDepth is in the map's own [0, 1] depth and @p penumbraUvPerDepth turns
/// it into a reach; both kinds of map reduce to this one linear form, the sun's
/// because its depth is linear and a local light's because the reciprocal of its
/// depth is. Zero at contact, which is what makes a shadow sharp where its
/// caster touches the ground, and capped at @p maxReachUv.
///
/// The same function sizes the blocker search: a blocker at the map's near
/// plane is the furthest one can be, so the search reaches as far as the kernel
/// ever could and a search that finds nothing has seen everything the kernel
/// would have read. mesh.frag carries the same arithmetic.
[[nodiscard]] float PcssPenumbraUv(float penumbraUvPerDepth, float gapDepth, float maxReachUv);

/// @brief The frame-wide numbers the sun's contact-hardening lookup needs.
struct SunPcssConstants
{
    /// The sun's angular radius as a tangent, times kSunDepthPerWidth, which is
    /// how many units of UV one unit of [0, 1] depth is as long as. That is the
    /// same in every cascade, so this needs no cascade term: the same gap in
    /// metres softens a shadow the same in all of them.
    float penumbraUvPerDepth = 0.f;
    /// kPcssMaxReachTexels of the map, in UV.
    float maxReachUv = 0.f;
    /// One texel's worth of [0, 1] depth, in every cascade alike. The unit the
    /// blocker threshold and the receiver's slope are measured in.
    float texelDepth = 0.f;
};

/// @brief The sun's contact-hardening constants at @p settings.
[[nodiscard]] SunPcssConstants SunPcssFrameConstants(const SunShadowSettings &settings);

/// @brief UV distance between the contact-hardened kernel's taps in
/// @p cascade, for a blocker @p blockerDistance world units in front of a
/// receiver the light meets head-on.
///
/// The step the shader takes: the penumbra over the Vogel disk's radius, which
/// is the kernel contact hardening always uses, under both the reach cap and
/// the world cap CascadeFilterTapStepUv applies. Reported so the arithmetic the
/// shader can only be looked at is also checkable.
[[nodiscard]] float CascadePcssTapStepUv(const ShadowCascade &cascade, const SunShadowSettings &settings,
                                         float blockerDistance);

/// @brief How far along the surface normal a sample is pushed, in world units,
/// before the shader scales it by the sine of the light's incidence.
///
/// The main defence against acne on this side, and the one the constants above
/// deliberately do not try to be. Moving the lookup off the surface covers a
/// texel's worth of the surface's own depth at any angle, where a constant
/// large enough to do the same at grazing incidence would detach every shadow
/// from its contact edge at head-on incidence.
///
/// Scaled by the cascade's texel and by nothing else — in particular not by the
/// filter's reach. The offset moves the lookup sideways, and sideways is the one
/// direction that walks it out from under a neighbouring occluder: at a concave
/// corner it escapes the very surface that shades the receiver, so a leak is
/// what it buys and a texel is all it may spend. Sizing it by the kernel instead
/// makes the widest filter the leakiest tier, which inverts what a quality
/// setting means. The taps' own self-shadowing is the receiver's plane's to
/// stop: each texel a tap reads is compared against the plane at that texel,
/// which leaves the corner where it is.
///
/// Its cost is bounded and worth stating: a lookup moved this far can read past
/// an occluder that is nearer than the offset, so the offset is also the largest
/// contact gap the shadow can show. That is why it is quoted in texels — the
/// error it hides scales with a texel, so the leak it trades for should too, and
/// raising the resolution then narrows both together.
[[nodiscard]] float CascadeNormalOffsetWorld(const ShadowCascade &cascade, const SunShadowSettings &settings);

} // namespace Assisi::Render
