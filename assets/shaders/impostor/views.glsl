// Where an impostor's photos were taken from, and how each was framed.
//
// The directions cover everything above the model's horizon: a square of
// 8 x 8 photos folded over the upper half of an octahedron, turned so that the
// square's rim is the horizon. Below it nothing is photographed, and a viewer
// down there is shown the photo from the horizon.

const int   kViewsAcross = 8; // Render::kImpostorViewsAcross
const float kLastView    = float(kViewsAcross - 1);

// Above this a direction is too near straight up to take "right" from.
const float kStraightUp = 0.9999;

struct ViewFrame
{
    vec3 right;
    vec3 up;
    vec3 toward; // from the model to the camera
};

// Must match Render::ImpostorViewFrame.
ViewFrame FrameToward(vec3 toward)
{
    vec3 right = toward.y > kStraightUp ? vec3(1.0, 0.0, 0.0) : normalize(cross(vec3(0.0, 1.0, 0.0), toward));
    return ViewFrame(right, cross(toward, right), toward);
}

// The direction photo @p view was taken from. Must match
// Render::ImpostorViewDirection.
vec3 ViewDirection(vec2 view)
{
    vec2  square = view / kLastView * 2.0 - 1.0;
    float x      = 0.5 * (square.x + square.y);
    float z      = 0.5 * (square.x - square.y);
    return normalize(vec3(x, 1.0 - abs(x) - abs(z), z));
}

// Where among the photos direction @p toward falls; its y is not negative.
vec2 ViewToward(vec3 toward)
{
    vec2 flat_ = toward.xz / (abs(toward.x) + abs(toward.y) + abs(toward.z));
    return (vec2(flat_.x + flat_.y, flat_.x - flat_.y) * 0.5 + 0.5) * kLastView;
}
