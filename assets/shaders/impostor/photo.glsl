// Which photo a card shows, and where in it.

const float kPhotosAcross = 8.0; // Render::kImpostorViewsAcross

// How near its edge a photo is read, as a share of its width: far enough in
// that blending between texels never reaches the next photo.
const float kPhotoEdge = 1.0 / 128.0;

layout(location = 0) in vec2 vPhoto;
layout(location = 1) in flat vec2 vPhotoCell; // its column and row

vec2 PhotoCoord()
{
    return (vPhotoCell + clamp(vPhoto, kPhotoEdge, 1.0 - kPhotoEdge)) / kPhotosAcross;
}
