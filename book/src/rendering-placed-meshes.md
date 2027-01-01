# Forests and other repeated models

A forest is the same few trees over and over. If every tree were an entity, the
processor would have to look at each one every frame, which takes 3 to 4
milliseconds for 50,000 of them. **`PlacedMeshes`**, in
`<Assisi/ECS/PlacedMeshes.hpp>`, is one component that draws them all from a file.

The file is a **placement list**: one line for each copy, saying what it is and
where it stands. The graphics card keeps the list and picks what is in view by
itself, so a forest costs the processor almost nothing.

Use it for anything that stands still and appears many times: trees, rocks,
logs, fence posts. The copies are **not entities**. They can't have components
of their own, move, or be picked in the editor. A tree that does something
special, such as one with a swing on it, should be an entity of its own.

## Try it: hide some trees

1. Open the editor on `levels/PlacedCheck.alvl`. It has 340 trees, stones and
   posts from one list.
2. Select the `Copies` entity. Its `PlacedMeshes` names the list, and the model
   for each kind of thing in it.
3. Add `0` to `hidden`. The first tree in the list disappears, and so does its
   shadow. Remove the `0` to bring it back.

## Add your own forest

### Step 1: Write a placement list

Make a text file whose name ends in `.aplc`, anywhere under `assets/`, such as
`assets/placements/forest.aplc`. The first line names the columns, and each
line after it is one copy:

```text
kind,x,y,z,yaw_rad,scale
pine,12.5,40.2,-8.0,0.7,1.1
pine,18.1,41.0,-3.5,2.9,0.9
boulder,15.0,40.4,-12.2,0.0,1.6
```

| Column | Meaning |
|---|---|
| `kind` | A name you choose, such as `pine`. |
| `x`, `y`, `z` | Where the copy stands, in metres from the entity. `y` is up. |
| `yaw_rad` | How far it is turned, in radians: 6.28 is a whole turn. |
| `scale` | Its size. `1` is the size of the model. |
| `pitch_rad`, `roll_rad` | How far it leans. You can leave these two out. |

The columns can be in any order, and other columns are ignored. Nobody writes
50,000 lines by hand: let a script or your terrain program write the file.

The engine doesn't put copies on the ground for you. Each `y` has to be the
ground's height there.

### Step 2: Place it

1. Create an entity and add `PlacedMeshes` to it.
2. Set `list` to your file.
3. Add one entry to `models` for each kind. Set its `kind` to the name in the
   file and its `mesh` to the model. A kind with no entry draws nothing.

Moving the entity moves every copy. Turning or scaling it does nothing.

When you save the list again, the open editor loads it by itself. If a line can't
be read, every copy disappears and the log names the line.

### Step 3: Give the models detail levels

Do this for every model you place in large numbers. A copy uses its
[detail levels](rendering-lod.md) until it is small on screen, and after that a
flat picture of itself, which the next section explains. A tree with 1,500
triangles up close and then 500 works well: a 20 metre tree changes to the
simpler one about 75 metres away. A third level is worth having too, because the
sun's shadows of trees use it.

## Far copies are flat pictures

A copy that covers less than an eighth of the screen's height is drawn as an
**impostor**: a flat card, always turned toward the camera, with a photo of the
model on it. A 20 metre tree becomes one about 150 metres away. A card is two
triangles, so a hillside of far trees costs very little.

You don't have to do anything for this. When a level has loaded, the engine
photographs each model from 64 directions, which takes a moment, and draws the
model itself until the photos are ready.

- **Light is not in the photos.** They hold only the model's own colours and
  which way its leaves face, so far trees follow the sun, the sky and shadows as
  near ones do, at any time of day.
- **The model fades into the picture**, as one detail level fades into the next,
  over the last quarter of the way: from about 115 to 150 metres for that tree.
  The photos show the detail level drawn just before, so the leaves stay where
  they are.
- **Walking around a tree fades from photo to photo**, so it doesn't jump from
  one side to the next.
- **Zooming in brings the model back**, because the copy is then larger on
  screen.
- **Changing a material** takes that model's photos again by itself.
- **Some models keep their mesh**: those with a material that glows, and those
  with fewer than 16 triangles, such as a box, which a card would not make
  faster.

Pictures suit things with rough outlines, such as trees, bushes and boulders. On
something with straight edges, such as a hut, the change from model to picture
can be easy to see. To turn pictures off for one kind, untick **Impostor** in its
`options`.

Each model's photos take about 7 MB of the graphics card's memory. On screens
larger than 1080p, sharper ones are worth having: see
[Graphics settings](rendering-settings.md#impostors).

## Hide and show copies while playing

Each copy has a **number**: its line in the file, counted from 0 and not
counting the first line, which names the columns. A copy's number is the same
for every player and every time the game runs.

```cpp
#include <Assisi/ECS/PlacedMeshes.hpp>

// The tree has been chopped down.
Assisi::ECS::HidePlaced(placed, treeNumber);

// It has grown back.
Assisi::ECS::ShowPlaced(placed, treeNumber);
```

The copy and its shadow are gone in the next frame. To drop a falling trunk where
the tree stood, spawn an entity there as you hide the tree.

- **Saving:** `hidden` is saved with the entity, so a saved game remembers which
  trees are gone.
- **Multiplayer:** add `Replicated` to the entity, and every player sees the same
  trees hidden. See [Multiplayer](multiplayer.md).
- **Adding a line in the middle of the file changes the numbers after it.** Once
  players have saved games, add new copies at the end.

## `PlacedMeshes` fields

| Field | What it does |
|---|---|
| `list` | The placement list. |
| `models` | For each kind: its name, its `mesh`, and its `options`: `CastsShadows` and `Impostor`, both on to begin with. |
| `hidden` | The numbers of the copies that are not there, in any order. |

## Limits

- **Copies are not solid.** Characters walk through them. Give the few that
  matter colliders on entities of their own.
- **[See-through materials](rendering-materials.md#see-through-materials) are not
  drawn.** Use a [masked](rendering-materials.md) material for leaves.
- **Every copy of a kind looks the same.** To have trees with other materials,
  make them another model and another kind.
- **At most 4,096 hidden copies for each list in multiplayer.** Split a larger
  forest into several lists.

## What a forest costs

Measured in a shipped build at 1080p without antialiasing, standing still, on a
desktop PC with an RX 9070 XT, with trees of 1,500, 500 and 150 triangles on a map 6 kilometres wide:

| Trees on the map | Graphics card, each frame |
|---|---|
| 50,000, spread evenly | 0.5 milliseconds |
| 100,000, spread evenly | 0.9 milliseconds |
| 200,000, spread evenly | 1.7 milliseconds |
| 52,683, in thick woods | 1.0 to 1.2 milliseconds |

The processor takes about 0.1 milliseconds for any of them. With the same
52,683 trees as entities, it took 3.3 to 4.2.

- **Only what is in view costs anything**, so a wide view over a valley costs more
  than standing in a small clearing.
- **A tree behind a hill is still drawn.** Only trees outside the view are left
  out.
- **Shadows are added to as the camera moves.** The sun's shadows are kept from
  frame to frame until the camera has moved far enough, and then only the edge it
  is moving toward is drawn. That frame costs more: running through the thickest
  woods, up to 0.6 milliseconds more. In these shadows a model with masked leaves
  is drawn one detail level simpler than on screen, which is hard to see and
  saves nearly half.
