// Whether a mesh is in view, and how large it is on screen: the tests
// Render::Frustum and Runtime::LodScreenSize make, for the shaders that decide
// what to draw.
//
// The includer defines CULL_PLANE(i), the i-th of the view's six planes as
// (nx, ny, nz, d) with its normal pointing inward and one unit long.

const uint kCullPlanes = 6u;

bool sphereCulled(vec3 center, float radius)
{
    for (uint i = 0u; i < kCullPlanes; ++i)
        if (dot(CULL_PLANE(i).xyz, center) + CULL_PLANE(i).w < -radius)
            return true;
    return false;
}

bool aabbCulled(vec3 aabbMin, vec3 aabbMax)
{
    for (uint i = 0u; i < kCullPlanes; ++i)
    {
        vec3 n = CULL_PLANE(i).xyz;
        vec3 positiveVertex = vec3(n.x >= 0.0 ? aabbMax.x : aabbMin.x,
                                   n.y >= 0.0 ? aabbMax.y : aabbMin.y,
                                   n.z >= 0.0 ? aabbMax.z : aabbMin.z);
        if (dot(n, positiveVertex) + CULL_PLANE(i).w < 0.0)
            return true;
    }
    return false;
}

// Whether a mesh placed by @p model, whose vertices the wind moves up to
// @p reach, is out of view: its sphere first, then the box around its own box,
// which is tighter.
bool meshCulled(mat4 model, vec4 sphere, vec3 localMin, vec3 localMax, float reach)
{
    if (sphereCulled(sphere.xyz, sphere.w + reach))
        return true;
    vec3 localCenter = 0.5 * (localMin + localMax);
    vec3 localExtent = 0.5 * (localMax - localMin);
    vec3 worldCenter = vec3(model * vec4(localCenter, 1.0));
    mat3 absBasis    = mat3(abs(model[0].xyz), abs(model[1].xyz), abs(model[2].xyz));
    vec3 worldExtent = absBasis * localExtent + reach;
    return aabbCulled(worldCenter - worldExtent, worldCenter + worldExtent);
}

// A sphere's diameter as a fraction of the viewport's height, seen from
// @p distance through a lens whose tan(fovY / 2) is @p tanHalfFovY, capped at 1
// where it fills the view. 0 when there is nothing to measure.
float lodSizeAt(float distance, float radius, float tanHalfFovY)
{
    if (!(tanHalfFovY > 0.0) || !(radius > 0.0))
        return 0.0;
    if (distance <= radius)
        return 1.0;
    return min(radius / (distance * tanHalfFovY), 1.0);
}

// The same for the sphere at @p center, seen from @p eye.
float lodScreenSize(vec3 center, float radius, vec3 eye, float tanHalfFovY)
{
    return lodSizeAt(length(center - eye), radius, tanHalfFovY);
}

// The least share a fading copy's own level has. 0 would mean it is not fading.
#define LEAST_FADE_SHARE 0.001

// How much of a copy of @p size still belongs to its own detail level, which is
// drawn down to @p least: 1 until it is within @p stretch, a share of that size,
// of the next. A draw that is fading passes it to mesh/fade.glsl.
float fadeShare(float size, float least, float stretch)
{
    if (!(stretch > 0.0) || !(least > 0.0) || size >= least * (1.0 + stretch))
        return 1.0;
    return max((size - least) / (least * stretch), LEAST_FADE_SHARE);
}
