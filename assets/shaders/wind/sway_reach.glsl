// The farthest the wind moves any vertex of a copy, for growing its bounds
// before it is tested against the view: Render::SwayReach.

// Must match the sum in Sway.cpp's SwayReach.
const float kSwayFarthest = 2.405;

float SwayReach(float lean)
{
    return lean * kSwayFarthest;
}
