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

// How near to equally close two photos are before a card is drawn from both, of
// 1 for the way from one photo to the next.
const float kPhotoFade = 0.3;

// The three photos around a direction, and how much of the card each gets.
struct PhotoMix
{
    vec2 first;  // the corner on this side of the square's diagonal
    vec2 low;    // the second is one column on from here, and the third one row
    vec3 shares; // together 1
};

// @p among is ViewToward's. The shares change evenly as it moves, so a card
// never changes all at once.
PhotoMix PhotosAround(vec2 among)
{
    vec2 low  = min(floor(among), kLastView - 1.0);
    vec2 past = among - low;
    bool far_ = past.x + past.y > 1.0;
    vec3 near = far_ ? vec3(past.x + past.y - 1.0, 1.0 - past.y, 1.0 - past.x)
                     : vec3(1.0 - past.x - past.y, past.x, past.y);
    vec3 shares = max(near - max(near.x, max(near.y, near.z)) + kPhotoFade, 0.0);
    return PhotoMix(far_ ? low + 1.0 : low, low, shares / (shares.x + shares.y + shares.z));
}
