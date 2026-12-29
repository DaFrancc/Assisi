# Ground from a heightmap

A **heightmap** is a greyscale picture of the ground seen from above. Each pixel
says how high the ground is there: black is the lowest point, white the highest.
A `Terrain` component, in `<Assisi/Runtime/TerrainComponents.hpp>`, turns one
into ground.

Use one for hills, valleys and plains, from a garden to a map several
kilometres wide. The engine draws the ground finely near the camera and coarsely
far away, so a large map costs little more to draw than a small one.

A heightmap has one height at each point, so it can't make an overhang, a cave
or an upright wall. Place [models](rendering-models.md) on the ground for those.

## Try it: change some ground

### Step 1: Open the terrain level

Open the editor on `levels/TerrainCheck.alvl`. It is a kilometre of grassy
hills. The steep hill on the left shades the ground beside it, and three blocks
stand in and around its shadow.

### Step 2: Make the hills higher

1. Select the `Ground` entity. Its `Terrain` has `lowest` `-20` and `highest`
   `140`: black in the picture is 20 metres below the entity, and white 140
   metres above it.
2. Set `highest` to `300`. The hills grow at once and so do their shadows.
3. Set it back to `140`.

### Step 3: Give it a texture

1. Set `material` to `materials/checker.amat`. Squares cover the ground.
2. Set `textureSize` to `20`. The squares are now five times as large, because
   the texture covers 20 metres before it repeats.

## Make your own ground

### Step 1: Get a heightmap

Make one in a terrain program, or in a painting program that can save 16-bit
greyscale. Save it as a `.png` that is:

- **Square.** Any size works. The engine resizes it to the nearest of 33, 65,
  129, 257, 513, 1025, 2049, 4097 and 8193 pixels, so those lose nothing.
- **Greyscale, 16 bits a pixel, with no transparency.** An 8-bit picture is
  refused. It has only 256 different heights, which would turn a hillside into
  steps like a staircase.
- **North at the top.** The top of the picture is the ground's north side, toward
  negative z, and its right side is east, toward positive x.

One pixel should cover between half a metre and two metres of ground. A map 1
kilometre wide needs about 1025 pixels; one 6 kilometres wide, 4097.

### Step 2: Say that it is a heightmap

1. Put the file anywhere under `assets/`, such as `assets/heightmaps/valley.png`.
2. The engine takes a new `.png` for a texture. In the asset browser, right-click
   the file and choose **Use as**, then **heightmap**.

### Step 3: Place it

1. Create an entity and add a `Terrain` to it.
2. Set `heightmap` to your file, and `material` to what covers the ground.
3. Set `width` to how many metres the ground is along each side.
4. Set `lowest` and `highest` to the heights of black and white. A terrain
   program tells you both.

The ground is centred on its entity. Moving the entity moves it; turning or
scaling the entity does nothing.

## `Terrain` fields

| Field | Meaning |
|---|---|
| `heightmap` | The heightmap. Nothing is drawn without one. |
| `material` | What covers the ground. Its textures repeat across all of it, their top to the north. |
| `width` | Metres along each side. |
| `lowest` | Where black is, in metres above the entity. |
| `highest` | Where white is, in metres above the entity. |
| `textureSize` | Metres the material's textures cover before they repeat. |

A level can have several `Terrain`s. They don't blend into each other: where two
meet, their edges must be at the same heights.

## How it is drawn

The ground is drawn in square patches, each a grid of 32 by 32 squares. Near the
camera a patch covers a little ground, with a corner at every pixel of the
heightmap. Each ring further out uses patches twice as wide, with half the
detail. As you walk toward a patch, its corners slide into their finer places, so
you never see the ground jump.

A narrow view, such as a rifle scope's, makes far ground larger on screen, so the
engine draws it in finer patches, as if you stood nearer. A small `fovDegrees` on
the [camera](rendering-camera.md) is all it takes.

The light on the ground is worked out from the whole heightmap at every distance,
so far hills keep their shape however coarse their patches are.

A level isn't ready to play until its heightmaps have loaded, so nobody sees it
without its ground.

## Limits

- **Nothing can stand on it yet.** The ground is only drawn; bodies fall through
  it.
- **One material covers all of it.**
- **It has no holes.** A cave's mouth has to be a model that hides the ground.
- **It casts shadows from the sun only,** not from spot and point lights.
- **It is seen from above.** From underneath, the ground is not drawn.

## What ground costs

Ground adds two passes to the frame (see
[How a frame is drawn](rendering-frame.md)), `terrain-depth` and `draw-terrain`,
and is drawn into the [sun's shadows](rendering-shadows.md). The cost grows with
how much of the screen the ground covers, and hardly at all with how large the
map is. A level without a `Terrain` pays nothing.

Measured on an AMD RX 9070 XT with the
[benchmark's settings](rendering-debugging.md#benchmarking-a-level-along-a-camera-route)
(1080p, 8× MSAA, Ultra shadows), in milliseconds of each frame:

| | Hills 1 km wide | Mountains 6 km wide |
|---|---|---|
| The two ground passes, standing still | 0.26 | 0.37 |
| The two ground passes, flying low at 70 metres a second | 0.25 | 0.33 |
| All of the sun's shadows, flying low | 0.04 | 0.05 |
| The whole frame, flying low | 0.59 | 0.66 |

A game at 60 frames a second has 16.7 milliseconds for each. The 6 kilometre map
has 36 times the ground of the other and costs a tenth of a millisecond more,
partly because its mountains fill more of the view. Standing still costs nothing
for shadows, which are kept from one frame to the next.

A heightmap also takes graphics memory: about 3 megabytes at 1025 pixels, 45 at
4097 and 180 at 8193.
