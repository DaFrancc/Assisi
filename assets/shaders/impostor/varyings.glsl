// mesh.frag's inputs for an impostor, as impostor.vert writes them, and its
// output.

#include "impostor/photo.glsl"

layout(location = 2) in flat uint vMaterialIndex; // row into the material table
layout(location = 3) in vec3 vCardPos;
layout(location = 4) in flat vec3 vTowardViewer;  // as long as a photo's depth reaches
layout(location = 5) in flat vec4 vTurn;          // the copy's rotation, as a quaternion
layout(location = 6) in float vViewZ;

layout(location = 0) out vec4 outColor;

// What a mesh interpolates between its vertices is read from the photo instead;
// SampleMaterial sets both.
vec3 vWorldPos;
vec3 vNormal;
// Only surfaces that lift their shadow lookups onto a curve read this.
const float vPlaneDistance = 0.0;
