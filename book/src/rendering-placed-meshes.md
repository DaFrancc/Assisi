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

### Step 4: Make it solid

So far everything walks through the copies. To have them stop characters, bullets
and falling objects:

1. In each entry of `models`, set `collisionAsset` to a model with the solid
   shape. A kind without one, such as grass, stays not solid.
2. Add a `Collider` to the same entity, and set its `shape` to `Placed`.

For a tree, make a small extra model of only the trunk and use that. If you
choose the tree itself, its shape is wrapped around the whole crown, and
characters bump into the air beside the trunk. You can also draw the trunk's
shape inside the tree's own file: see
[Collision from a model](physics-model-collision.md). For a boulder, its own
model is fine.

Each copy is as large, and turned the same way, as it is drawn. They never move,
so the entity can't have a `RigidBody` or be a child of something that does.
`friction`, `restitution` and the collision channels are set on the `Collider` and
are the same for every copy.

The editor draws green lines around the solid copies within 50 metres of the
point you are looking at. While you drag a number in the inspector with the
forest selected, they stay as they were and catch up when you let go.

## Find out which copy was hit

A hit on a solid copy gives the forest's entity, and the copy's **number** in
`placed`. The number is its line in the file, counted from 0 and not counting the
first line, which names the columns. It is the same for every player and every
time the game runs.

```cpp
const std::optional<Assisi::Physics::QueryHit> hit =
    ctx.world.physics.CastRay(eye, forward * kAxeReach, filter, player);
if (hit.has_value() && hit->placed.has_value())
{
    ChopTree(hit->entity, *hit->placed);
}
```

`placed` is empty when what was hit isn't a copy.
[Contact events](physics-contacts.md#contact-events) have the same number:
`placed` for `entity` and `otherPlaced` for `other`. Touching two trees at once is
two contacts.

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

Use the copy's number, as above:

```cpp
#include <Assisi/ECS/PlacedMeshes.hpp>

// The tree has been chopped down.
Assisi::ECS::HidePlaced(placed, treeNumber);

// It has grown back.
Assisi::ECS::ShowPlaced(placed, treeNumber);
```

The copy and its shadow are gone in the next frame. A solid copy stops being solid
too, and what rested on it falls. Showing it makes it solid again.

- **Saving:** `hidden` is saved with the entity, so a saved game remembers which
  trees are gone.
- **Multiplayer:** add `Replicated` to the entity, and every player sees the same
  trees hidden. See [Multiplayer](multiplayer.md).
- **Adding a line in the middle of the file changes the numbers after it.** Once
  players have saved games, add new copies at the end.
- **Deleting a line changes the numbers after it too.** To take a copy out for
  good once players have saved games, keep its line and change its `kind` to a
  name with no entry in `models`, such as `removed`. Nothing is drawn or solid
  there, and every other copy keeps its number.

## Swap a copy for a real object

A copy can't take damage, fall over or be picked up. When something should happen
to one, swap it for an object that can. A tree that can be chopped down goes
through three stages:

1. **A copy in the forest**, until someone hits it.
2. **A standing tree**, a real object in the same place, which counts the hits.
3. **A cut tree**: a stump that stays, and a log that falls.

Here is how to make one:

1. Make a [blueprint](levels-and-blueprints.md#blueprints) for the standing tree,
   such as `blueprints/StandingPine.abp`. Give it one entity named `Tree`, at the
   origin, with:
   - a `MeshRenderer` with the same model as the copy
   - a `Collider` with the `Convex` shape, and the same `collisionAsset` as the copy
   - a component of your own that counts the hits, like `Choppable` below

   Don't add a `RigidBody`: this tree doesn't move.
2. In your modelling program, cut the tree in two a little above the ground, and
   make a collision model for each half. Then make a blueprint for the cut tree,
   such as `blueprints/CutPine.abp`, with two entities at the origin:
   - `Stump`, with the lower half and a `Collider`
   - `Log`, with the upper half, a `Collider` and a `RigidBody` with a `mass`
3. Set the standing tree's `cutBlueprint` to `blueprints/CutPine.abp`.
4. In the forest's `PlacedMeshes`, find the tree's entry in `models` and set its
   `blueprint` to `blueprints/StandingPine.abp`. Each kind has its own, so an oak
   can turn into an oak.

`SwapPlaced` hides a copy and spawns its kind's blueprint in the same place,
turned the same way and the same size. Call this from an `Update` system when the
axe hits something:

```cpp
ACOMP()
struct Choppable
{
    AFIELD() Assisi::Core::AssetPath cutBlueprint;
    AFIELD() int32_t hitsLeft = 5;
};
```

```cpp
#include <Assisi/App/BlueprintVerbs.hpp>

using namespace Assisi;

void HitTree(App::World &world, const Physics::QueryHit &hit, glm::vec3 direction)
{
    ECS::Entity tree = hit.entity;
    if (hit.placed.has_value())
    {
        // The first hit: this copy becomes a real tree.
        const std::optional<ECS::InstanceId> standing = App::SwapPlaced(world, hit.entity, *hit.placed);
        if (!standing.has_value())
        {
            return; // The log says why.
        }
        tree = App::FindMember(world, *standing, "Tree");
    }

    Choppable *choppable = world.scene.GetMut<Choppable>(tree);
    if (choppable == nullptr || --choppable->hitsLeft > 0)
    {
        return;
    }

    // The last hit: the standing tree becomes a stump and a log.
    const ECS::Transform place = *world.scene.Get<ECS::Transform>(tree);
    const Core::AssetPath cutBlueprint = choppable->cutBlueprint;
    world.scene.Destroy(tree);
    const std::optional<ECS::InstanceId> cut = App::SpawnBlueprint(world, cutBlueprint.View(), place);
    if (cut.has_value())
    {
        const ECS::Entity log = App::FindMember(world, *cut, "Log");
        world.scene.GetMut<Physics::BodyState>(log)->angularVelocity =
            glm::cross(glm::vec3(0.f, 1.f, 0.f), direction) * kTipSpeed;
    }
}
```

A `kTipSpeed` of 1 (radians per second) tips a log 6 metres tall and 1 metre
across, and it is down in about two seconds. A wider log needs more.

**Don't make the whole tree fall.** Its foot is partly in the ground, and physics
pushes apart things that start inside each other, so it shakes, jumps or drops
through the ground. The log must start above the ground, and its collision model
must not reach into the stump.

- **If the swap can't be made, nothing changes.** That happens when the copy is
  already hidden or isn't solid, or when its kind has no `blueprint`.
- **To put the tree back**, remove the stump and the log, and call `ShowPlaced`
  with the tree's number.
- **In multiplayer**, only the host swaps copies. Add `Replicated` to the
  entities in both blueprints, as well as to the forest, so every player sees the
  tree fall.

## `PlacedMeshes` fields

| Field | What it does |
|---|---|
| `list` | The placement list. |
| `models` | For each kind: its name, its `mesh`, the `collisionAsset` that makes it solid, the `blueprint` it can be swapped for, `sway` for [how far the wind moves it](rendering-wind.md#make-a-model-sway), and its `options`: `CastsShadows` and `Impostor`, both on to begin with. |
| `hidden` | The numbers of the copies that are not there, in any order. |

## Limits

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

- **Making the trees solid costs almost nothing each frame.** All 52,496 trees in
  one map add about 16 MB of memory and 0.02 seconds of loading, whether they are
  one kind or eight.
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
