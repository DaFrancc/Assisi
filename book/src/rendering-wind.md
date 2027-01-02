# Wind

A level's wind comes from one `Wind` component, in
`<Assisi/Runtime/WindComponents.hpp>`. The clouds drift with it, the sea and
lakes grow waves from it, and trees and plants bend in it. Put it on any entity.
A level without one has still air: the clouds hang where they are, the trees
stand still, and the water is flat apart from an ocean's swell.

## Try it: change the wind

### Step 1: Give the clouds a wind

Open the editor on `levels/CloudCheck.alvl`. Its clouds don't move, because
the level has no wind.

1. Click **+** in the **Entities** panel. You get an empty entity, selected.
2. In the **Inspector**, type `Wind` in the **Add Component** box and press
   **Enter**. The clouds start to drift east, and their shadows cross the plain
   with them.
3. Set `bearingDegrees` to `0`. The clouds turn and drift north.

### Step 2: Change the sea's wind

Open `levels/WaterCheck.alvl`. Select the `Wind` entity: `speed` is 10.

1. Set `speed` to `20`, a gale. The sea's waves grow taller and longer, and
   their crests sharpen. Ripples run across the lake with the wind.
2. Set `speed` to `4`. The lake calms: its banks keep a third of the wind off,
   so the steady wind leaves too little at the water to raise ripples, and
   they show only in patches where gusts cross it.
3. Set `speed` to `2`. Even the strongest gusts are too weak now, and the lake
   only rocks on its swell.
4. Set `speed` to `0`. Only the long swell still rolls through the sea, and the
   lake only rocks.

## `Wind` fields

| Field | Meaning |
|---|---|
| `speed` | The wind's speed in metres per second, from `0` to `40`. A breeze is about 5, a gale about 20. |
| `bearingDegrees` | The compass bearing the wind blows **toward**: `0` is north, `90` east. |
| `gustFactor` | How much stronger the strongest gusts are than `speed`, from `1` to `3`. The default `1.5` gusts to half as fast again and lulls to half as fast; `1` is a steady wind. |
| `wanders` | Turn it on for a wind that slowly turns and changes in strength by itself. See [Let the wind change by itself](#let-the-wind-change-by-itself). |
| `wanderDegrees` | How far it may turn to either side of `bearingDegrees`, from `0` to `180`. The default is `30`. |
| `wanderMinSpeed`, `wanderMaxSpeed` | The slowest and the fastest it may blow, in metres per second, from `0` to `40`. The defaults are `5` and `11`. While `wanders` is on, they replace `speed`. |
| `wanderSeed` | Any whole number. Two levels with the same settings and different seeds turn and change at different moments. |

`speed` means the same thing as a weather forecast's wind speed: the average
over ten minutes, 10 metres above the ground. A forecast gives the bearing the
wind blows **from**, so add or take away 180 to use one: a wind "from the
west" blows toward `90`.

## Let the wind change by itself

By default, the wind blows as you set it for as long as the level runs. Real
wind turns, freshens and drops over minutes. To get that:

1. Open `levels/WaterCheck.alvl` and select the `Wind` entity.
2. Tick `wanders`. The fields below it stop being grey, and `speed` turns grey:
   the wind now blows between `wanderMinSpeed` and `wanderMaxSpeed`.
3. Watch the sea for a few minutes. Its waves turn with the wind, and grow and
   shrink as it freshens and drops. The clouds turn too.

It changes slowly and never jumps: it takes about two minutes to go from one
direction to the next. Its changes repeat after about an hour.

Pick the two speeds to suit the weather:

| Weather | `wanderMinSpeed` | `wanderMaxSpeed` |
|---|---|---|
| A calm, sunny day | `1` | `4` |
| A breezy day | `5` | `11` |
| A storm | `15` | `25` |

Gusts come on top: with the default `gustFactor` of `1.5`, a wind of `4` gusts to
`6`. Lower `gustFactor` for a calmer day.

Set `wanderDegrees` to `0` for a wind that only changes in strength, or give both
speeds the same number for one that only turns.

In a multiplayer session, every player has the same wind at the same moment,
even one who joined late. Its changes aren't sent over the network: each machine
works them out from the time.

## Gusts

The wind is not steady: patches of stronger and weaker wind, about 60 metres
long and half as wide, drift across the level with it and change as they go.
Every machine in a session sees the same gusts at the same moment, so nothing
about them is sent over the network.

Ripples on water follow the gusts: in a light wind, they appear only where a
gust is strong enough to raise them. Trees follow the same gusts, so you can see
one cross a lake and then bend the trees on the shore. The clouds keep to the
steady wind.

## Make a model sway

The wind moves a model only if its file says how. A rock's file says nothing, so
it stands still and costs nothing extra.

### Step 1: Add the numbers to the model

Each vertex needs four numbers from 0 to 1, in an attribute named `_WIND`. A
**vertex** is a corner of the model's triangles, and an **attribute** is a value
stored for each one.

| Number | What it says | What to give it |
|---|---|---|
| 1st | How far the branch carries this vertex | `0` on the trunk, rising to `1` at the tip of a branch |
| 2nd | Which branch it is on | Any number, the same for the whole branch. Branches with different numbers swing at different moments |
| 3rd | Which leaf it is on | Any number, the same for the whole leaf |
| 4th | How far it flutters | `0` for wood and where a leaf is attached, rising to `1` at the leaf's free edge |

**Where two parts join, they must move together, or they come apart in the wind:**

- Where a branch leaves the trunk, its 1st number is `0`, as the trunk's is.
- Where a leaf is attached to a branch, it has the branch's 1st and 2nd numbers,
  and its 4th is `0`.

The trunk's numbers are all `0`, or left out. The engine bends the whole model with its
height: nothing at its foot, most at its top. So put the model's origin where it
meets the ground.

In a glTF file, `_WIND` holds four floats for each vertex (type `VEC4`). Blender
exports an attribute whose name starts with an underscore when **Attributes** is
ticked under **Data → Mesh** in its glTF export settings. Give every detail level
of the model the numbers too.

If the attribute has another shape, such as three numbers, the log says so and it
is ignored.

### Step 2: Put it in a level with wind

Put the model in a level, on a `MeshRenderer` or in a
[forest](rendering-placed-meshes.md), and add a `Wind` with a `speed` of `10`. It
leans the way the wind blows and swings about that. Two of them side by side don't
move together.

### Step 3: Choose how far it moves

Set `sway` on its `MeshRenderer`, or on its model in the `PlacedMeshes`:

- `1` moves it as far as the engine thinks a tree would move. In a wind of 10
  metres per second, the top of a 20 m tree leans about 1 m.
- More than `1`, up to `4`, suits grass and thin stems.
- `0` keeps it still. Use it for a felled tree: lying on the ground, it would
  otherwise still bend as if it stood.

### How far off models sway

Only models near the camera sway. Toward the edge they move less and less, so you
don't see one stop. The distance is the player's choice:
[`sway.radius`](rendering-settings.md#sway).

### Their shadows stand still

A swaying tree's shadow doesn't move. Redrawing the shadows of a whole forest
every frame would cost more than drawing the forest.

## Who reads the wind

- **Clouds** drift with it, half as fast again as the wind. Near the ground,
  friction slows the wind; up where the clouds are, it blows 1.25 to 2 times
  as fast. See [Sky and time of day](rendering-sky.md#clouds).
- **Water** grows waves from it. The waves on an `Ocean` and a `Lake` run the
  way the wind blows, and grow with its speed and with how far it has blown
  over the water. Ripples come and go with the gusts. An ocean's swell, and a
  lake's gentle swell, are their own. See [Water](rendering-water.md).
- **Models** whose files say how bend in it, harder where a gust passes. See
  [Make a model sway](#make-a-model-sway).

## Limits

- **One wind for the whole level.** A sheltered valley gets the same wind as
  an open ridge. With two `Wind` components, the first found is used and the
  log says so.
- **The gusts are the same size everywhere.** They don't change behind a hill
  or a wood.
- **Setting the wind during play makes the waves and the gusts jump.** Both are
  laid out for the speeds and the bearing you set, so new ones lay them out
  again. Set the wind when the level loads, and let it change with `wanders`,
  which doesn't make them jump. The clouds never jump, but a player who joins
  after you set the wind sees them in another place.
- **Flat pictures don't sway.** A tree far enough off to be drawn as its
  [picture](rendering-placed-meshes.md#far-copies-are-flat-pictures) stands still.
- **It's only what you see.** A tree's collision stays where the tree stands in
  still air.
