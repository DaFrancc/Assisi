# Ground from a heightmap

A **heightmap** is a greyscale picture of the ground seen from above. Each pixel
says how high the ground is there: black is the lowest point, white the highest.
A `Terrain` component, in `<Assisi/ECS/Terrain.hpp>`, turns one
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

### Step 4: Make it solid

So far the ground is only drawn, and everything falls through it. To let
characters and objects stand on it:

1. Add a `Collider` to the same entity.
2. Set its `shape` to `Terrain`.

The collider takes its heights and size from the `Terrain` beside it, so there is
nothing else to set, and changing the `Terrain` changes both. `friction` and
`restitution` work as on any [collider](physics.md#collider-fields).

The editor draws green lines over solid ground, around the point you are looking
at. They show the shape that objects stand on. If you don't see them, press
**F11** and tick **Editor Overlays** in the **Rendering** section. They are
hidden while you play.

While you drag a number in the inspector with solid ground selected, the lines
stay as they were. They catch up within about a second of letting go, as the solid
ground is built in the background. The same goes for a heightmap you save again.

## Cover it with several materials

Start with a few picks. They already give grass on the flat, rock on the slopes
and a different ground in each part of the map. Change single numbers later, only
where the result isn't what you want.

`levels/GroundCheck.alvl` uses everything below. Open it to see each part at work.

### Step 1: Pick a steep material

Set `steepMaterial` on the `Terrain`, such as to rock. The ground turns from
`material` to it where it is steeper than about 35 degrees.

### Step 2: Mark the areas

An **area** is a part of the map with its own ground, such as a forest or a
swamp. A picture says where each one is:

1. Paint a square, greyscale, 8-bit `.png` of the map seen from above, north at
   the top. Fill each area with one grey of its own, such as 0 for the meadow and
   100 for the swamp. Use a hard brush: a soft one leaves other greys between two
   areas.
2. Put it under `assets/`, right-click it in the asset browser, choose **Use as**,
   then **ground mask**.
3. Set the `Terrain`'s `areaMap` to it.
4. Under `areas`, press **+ Add**. Set `grey` to the area's grey, and
   `flatMaterial` and `steepMaterial` to what covers it. Leave `steepMaterial`
   empty to cover its slopes as its flat ground.

A grey with no entry in `areas` is covered by the `Terrain`'s own materials.

### Step 3: Pick how areas meet

Each area has an `edge`, and so does the `Terrain` for the ground outside them:

| `edge` | How it turns into the area beside it |
|---|---|
| `Soft` | Mixed over several metres, along a ragged line. |
| `Hard` | At once, along a nearly straight line. |
| `Wide` | Slowly, over tens of metres. |

Where two areas meet, the harder of their two edges is used.

### Step 4: Change what you don't like

The ground updates as you change each of these:

- **A number.** Open `changes` on the `Terrain`, an area or a border. It lists the
  slope where the steep material starts, how gradually it does, and how wide and
  how ragged the edge is. Grey numbers follow your picks. Drag one to set it
  yourself: it then stays as you set it, whatever you pick. **Reset** makes it
  follow the picks again.
- **One more material,** such as snow on the high ground. Add it to `layers` and
  set the heights and slopes it lies between. The `Terrain`'s own layers cover
  the areas that have no materials of their own; the others have their own
  `layers`.
- **One border.** Add it to `borders` with the greys of its two areas, and it
  replaces what their own edges say. Give it a `stripWidth` and a `flatMaterial`
  to lay a strip between them, such as mud around a lake.
- **A path, or anything else drawn by hand.** Paint another greyscale picture,
  white where the material goes, black where it doesn't and grey where it only
  partly covers. Make it a **ground mask** too, then add it to `paint` with its
  material. Paint lies over everything else, and later entries over earlier ones.

### Choose textures for ground

- **1024 pixels is enough** for a texture that covers 4 metres.
- **Give rough ground an occlusion map.** Where two materials meet, the high parts
  of one stand out of the other, such as stones out of sand. The heights come from
  the occlusion map, or from how bright the colour is when there is none.
- **Avoid one striking detail.** The engine evens out large light and dark patches
  with distance, so repeats don't show in rows. Near the camera, a single white
  stone still appears once in every repeat.

## `Terrain` fields

| Field | Meaning |
|---|---|
| `heightmap` | The heightmap. Nothing is drawn without one. |
| `material` | What covers the ground, or its flatter parts when there is a `steepMaterial`. |
| `steepMaterial` | What covers steep ground. Without one, slopes look as flat ground does. |
| `areaMap` | The ground mask whose greys say which area each spot is in. |
| `areas` | What covers each area. |
| `borders` | Where two areas meet in a way of their own. |
| `paint` | Materials painted by hand, each with its mask. |
| `layers` | More materials, each between two slopes and two heights. |
| `changes` | The numbers set by hand. |
| `edge` | How ground outside every area turns into an area beside it. |
| `width` | Metres along each side. |
| `lowest` | Where black is, in metres above the entity. |
| `highest` | Where white is, in metres above the entity. |
| `textureSize` | Metres the materials' textures cover before they repeat. |
| `materialSpacing` | Metres between the points that remember which material is where. See [What ground costs](#what-ground-costs). |

Textures lie with their top to the north. On steep ground they are laid from the
side instead, so they don't stretch down a cliff.

A level can have several `Terrain`s. They don't blend into each other: where two
meet, their edges must be at the same heights.

## Solid ground

- **It never moves.** Don't add a `RigidBody` or a `Character` to the ground's
  entity or to one of its parents. The engine logs an error and leaves the ground
  out of physics.
- **Objects rest on the ground as it is drawn up close.** Far away the ground is
  drawn more coarsely, so an object in the distance can look slightly sunk or
  raised.
- **A dedicated server has the same ground.** It reads the heightmap without a
  graphics card.
- **It is only a surface.** Something placed under the ground falls away from it.

It costs loading time and memory, on top of what drawing takes. A map 6
kilometres wide with 4097 pixels adds about 0.6 seconds to loading and 39
megabytes of memory. Moving one character over its hills takes 0.1 to 0.2
milliseconds a step. Both were measured in a shipped build on a desktop PC.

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

Which materials cover the ground is worked out once, when the level loads, and
again in the editor when you change something. The result is a grid of points,
each remembering the two strongest materials there and how they mix. Far away, the
engine draws one small picture of the whole ground's colours instead of the
materials, and fades from one to the other.

Near the camera, the materials are mixed once and kept, not mixed again in every
frame. The engine keeps ten square pictures of the ground around the camera. The
finest shows 4 millimetres in each pixel and reaches about 4 metres from you. Each
of the others covers twice the width of the one before with half the detail, and
the coarsest reaches 2 kilometres. As you move, only the strips of ground that come
into reach are painted. Turning around paints nothing.

Two kinds of ground are not kept, and are mixed in every frame, which looks the
same and costs more:

- **Slopes steeper than 45 degrees.** The pictures are taken from above, where a
  cliff is too thin to show.
- **All of a `Terrain` that uses an unusual material:** one that glows, or changes
  `BaseDiffuseRoughness`, `SpecularWeight`, `SpecularColor` or `SpecularIor`, or
  whose specular anti-aliasing differs from the others'.

A level isn't ready to play until its heightmaps and materials are ready, so nobody
sees it without its ground.

## Limits

- **Solid ground is slow to change.** Changing the heightmap, width or heights
  while playing builds it again, which freezes a large map for a moment.
- **At most 256 materials cover one `Terrain`.** The rest are left out, and the
  log says so.
- **Two materials mix at any spot.** Where three meet, the weakest is left out.
- **It has no holes.** A cave's mouth has to be a model that hides the ground.
- **It casts shadows from the sun only,** not from spot and point lights.
- **It is seen from above.** From underneath, the ground is not drawn.

## What ground costs

Ground adds two passes to the frame (see
[How a frame is drawn](rendering-frame.md)), `terrain-depth` and `draw-terrain`,
and is drawn into the [sun's shadows](rendering-shadows.md). The cost grows with
how much of the screen the ground covers, and hardly at all with how large the
map is. A level without a `Terrain` pays nothing.

Measured on an AMD RX 9070 XT, with the camera standing still a few metres above
the ground and the
[benchmark's settings](rendering-debugging.md#benchmarking-a-level-along-a-camera-route)
(1080p, 8× MSAA, Ultra shadows). Each number is the two ground passes together, in
milliseconds of each frame:

| | Hills 1 km wide | Mountains 6 km wide |
|---|---|---|
| One material | 0.56 | 0.54 |
| Several materials, areas, a border and paint | 0.58 | 0.55 |

The mountains are the average of four places. A game at 60 frames a second has 16.7
milliseconds for each frame. Several materials cost hardly more than one, because
they are mixed once and kept (see [How it is drawn](#how-it-is-drawn)). Where they
can't be kept, the same views take up to 0.82.

Painting the ground that comes into reach adds to that while the camera moves: about
0.1 milliseconds a frame at a run, at 60 frames a second. When a level starts, or
the camera jumps far away, everything is painted again, which adds about 1
millisecond to each of the next 5 frames.

Ground in the sun's shadows adds about 0.05 milliseconds while the camera moves, and
nothing while it stands still.

A heightmap takes graphics memory: about 3 megabytes at 1025 pixels, 45 at 4097
and 180 at 8193. Ground of several materials also remembers which is where, once in
graphics memory and once in ordinary memory. How much depends on
`materialSpacing`. On a map 6 kilometres wide:

| `materialSpacing` | Each copy | Work when the level loads |
|---|---|---|
| `1.5` | 67 megabytes | 0.11 seconds |
| `3` | 17 megabytes | 0.06 seconds |

Use `3` on a map that large. Borders are a little softer up close, and it draws
just as fast. A map 1 kilometre wide takes about 1 megabyte at `1.5`.

The kept ground near the camera takes 92 megabytes of graphics memory, whatever the
size of the map. A level whose ground can't be kept doesn't take it.

The picture of far ground adds up to 22 megabytes of graphics memory. Each
material's textures are loaded once, however much ground they cover, and only those
the `Terrain` uses are loaded.
