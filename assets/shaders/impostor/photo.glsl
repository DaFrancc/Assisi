// Which photo a card shows, and where in it.

const float kPhotosAcross = 8.0; // Render::kImpostorViewsAcross

// How near its edge a photo is read, as a share of its width: far enough in
// that blending between texels never reaches the next photo.
const float kPhotoEdge = 1.0 / 128.0;

vec2 CoordIn(vec2 cell, vec2 photo)
{
    return (cell + clamp(photo, kPhotoEdge, 1.0 - kPhotoEdge)) / kPhotosAcross;
}

#ifdef ASSISI_SHADOW

layout(location = 0) in vec2 vPhoto;
layout(location = 1) in flat vec2 vPhotoCell; // its column and row

vec2 PhotoCoord()
{
    return CoordIn(vPhotoCell, vPhoto);
}

vec2 PhotoSlope()
{
    return vPhoto / kPhotosAcross;
}

#else

#include "mesh/noise.glsl"

layout(location = 0) in vec4 vPhotoAB;
layout(location = 1) in vec2 vPhotoC;
layout(location = 7) in flat vec4 vPhotoCells;  // the first photo's column and row, and the corner below the others
layout(location = 8) in flat vec2 vPhotoShares; // the first's and the second's

// Away from the pattern mesh/fade.glsl reads, or a card that is still partly a
// mesh would show one photo more than its share.
const vec2 kPhotoPattern = vec2(47.0, 17.0);

// A dot pattern gives each pixel to one of three photos. Their colours are not
// mixed: a thin trunk is in another place in each, and would be faint in all.
vec2 PhotoCoord()
{
    float place = InterleavedGradientNoise(gl_FragCoord.xy + kPhotoPattern);
    if (place < vPhotoShares.x)
    {
        return CoordIn(vPhotoCells.xy, vPhotoAB.xy);
    }
    place -= vPhotoShares.x;
    return place < vPhotoShares.y ? CoordIn(vPhotoCells.zw + vec2(1.0, 0.0), vPhotoAB.zw)
                                  : CoordIn(vPhotoCells.zw + vec2(0.0, 1.0), vPhotoC);
}

// What to take the photo's slopes from. Pixels side by side may show different
// photos, so PhotoCoord itself jumps between them.
vec2 PhotoSlope()
{
    return vPhotoAB.xy / kPhotosAcross;
}

#endif
