# Audio

Every game with a window has audio. The engine opens the player's sound device
when the game starts, and everything the game plays goes through one **mixer**.
A dedicated server has no audio at all.

If no sound device will open, the game still runs, silently. Sounds still start
and finish on time, so nothing that waits for one gets stuck.

## Buses

The mixer groups sounds into **buses**. Each bus has its own volume, and a
sound's final volume is its bus's volume times the volume of every bus above
it. Turning down `SFX` turns down every sound effect at once; turning down
`Master` turns down everything.

Every game has these buses:

```text
Master
├── Music
├── SFX
├── Ambient
├── UI
└── Voice
```

| Bus | What goes in it |
|---|---|
| `Master` | Everything, through the buses below it. |
| `Music` | Music tracks. |
| `SFX` | Sound effects: footsteps, gunshots, impacts. |
| `Ambient` | Background sound: wind, rain, crowds. |
| `UI` | Menu clicks and hovers. |
| `Voice` | Dialogue and voice chat. |

Volumes go from 0 (silent) to 1 (full). A volume change fades over a fiftieth
of a second rather than jumping, so moving a slider never clicks.

## Your own buses

To give a group of sounds its own volume, declare a bus in
`assets/config/buses.json`:

```json
{
  "version": 1,
  "type": "BusConfig",
  "buses": [
    { "name": "Footsteps", "parent": "SFX", "volume": 0.8 },
    { "name": "Gravel", "parent": "Footsteps" }
  ]
}
```

| Field | What it does |
|---|---|
| `name` | The bus's name. It can't repeat another bus's name, including a default one. |
| `parent` | The bus this one feeds into: a default bus, or one declared **earlier** in the list. |
| `volume` | The volume it starts at, from 0 to 1. Defaults to 1. |

If the file breaks one of these rules, the game logs a warning and uses only
the default buses. A game can declare up to 58 buses of its own.

## Volumes the player sets

A bus's volume is the player's: there is one way to set it, through the
player's settings, so nothing in the game can overwrite what they chose.
Systems reach the settings through `ctx.settings`.

### Showing the volumes

A settings screen lists the buses and shows each at its current volume:

```cpp
for (const std::string_view bus : ctx.settings->Buses())
{
    const float volume = ctx.settings->BusVolume(bus).value_or(1.0f);
    // Show a slider named `bus`, set to `volume`.
}
```

- `Buses()` gives every bus the game has, the default ones and your own, each
  parent before the buses under it.
- `BusVolume(bus)` gives the player's volume for that bus if they set one, and
  the volume `buses.json` gives it otherwise. It's empty for a name the game has
  no bus for.

### Changing a volume

A volume changes when the player chooses one, so the system that changes it
reacts to an [event](events.md) rather than doing work every frame. Your
settings screen pushes the event when the player confirms a volume:

```cpp
AEVENT()
struct BusVolumeChosen
{
    Assisi::Core::InternedString bus;
    float volume = 1.0f;
};
```

and a system applies and saves whatever was chosen:

```cpp
void ApplyChosenVolumesSystem(Assisi::App::SystemContext &ctx)
{
    const Assisi::Core::EventSpan<BusVolumeChosen> chosen = ctx.events.Read<BusVolumeChosen>();
    if (chosen.size() == 0 || ctx.settings == nullptr)
    {
        return;
    }
    for (const BusVolumeChosen &choice : chosen)
    {
        ctx.settings->Options().busVolumes[std::string{choice.bus.View()}] = choice.volume;
    }
    ctx.settings->ApplyAudio();
    ctx.settings->Save();
}
```

On a frame where nothing was chosen, which is almost every frame, the system
returns at once. Otherwise it takes three steps:

1. `ctx.settings->Options().busVolumes[...] = choice.volume;` records each
   choice in the options held in memory. `busVolumes` maps bus names to
   volumes, and holds only the buses the player has set. Nothing sounds
   different yet.
2. `ctx.settings->ApplyAudio();` hands every volume in `busVolumes` to the mixer,
   which fades each bus to it, and applies the player's [speakers](#speakers). A name the game has no bus for is skipped and
   logged. In a dedicated server, which has no audio, this does nothing.
3. `ctx.settings->Save();` writes the options to `options.json`, so the volume
   survives a restart. When the game starts, it reads the file and applies the
   volumes itself.

The steps are separate so a screen can change several settings and apply them
together, try a volume while a slider moves without saving it, and save once
when the screen closes.

`ctx.settings` is null only where systems run without a game around them, such
as in tests. Check it first, as you would `ctx.ui`.

Lowering the music for a cutscene is the game's choice, not the player's, so it
isn't done by changing a bus's volume. A way to do that on top of the player's
volume, without changing it, is planned.

Volumes are saved in `options.json` by bus name, and only for buses the player
has changed. Every other bus keeps the volume `buses.json` gives it, even if you
change that volume in a later version:

```json
{
    "audio": {
        "volumes": {
            "Music": 0.5
        }
    }
}
```

A saved volume for a bus the game no longer has is kept in the file but not
used, so it comes back if the bus does.

## Sound files

The engine reads three formats:

| Format | Good for |
|---|---|
| `.wav` | Short sounds played often, such as clicks and footsteps. It is not compressed, so it plays with no decoding cost but takes the most space. |
| `.ogg` (Ogg Vorbis) | Long sounds such as music and ambience, where size matters most. |
| `.flac` | Long sounds that must stay lossless. |

A file ships in the format you authored it in; the engine never converts one.
The extension must be lowercase.

MP3 is not supported. Convert an MP3 to Ogg Vorbis or FLAC first, with a tool
such as [ffmpeg](https://ffmpeg.org) or [Audacity](https://www.audacityteam.org):

```sh
ffmpeg -i music.mp3 -c:a libvorbis -q:a 6 music.ogg
```

Decoding is done by [miniaudio](https://github.com/mackron/miniaudio), and Ogg
Vorbis by the [stb_vorbis](https://github.com/nothings/stb) copy that ships
with it.

### Sounds are assets

A sound file in `assets/` is an asset of the `sound` kind. When the editor
first sees a `.wav`, `.flac` or `.ogg`, it writes that kind into the file's
`.aast` sidecar.

The cook decodes every sound once to check it. A file that does not decode
fails the cook, naming the file, instead of failing in a player's game. A sound
that decodes ships exactly as you authored it.

A component refers to a sound by its id, like any other asset:

```cpp
AFIELD() Assisi::Core::AssetId clip;
```

The engine loads it in the background when an emitter that plays it is placed.
A missing or broken sound logs one warning and is not loaded again.

A [movie](ui-movies.md) with sound works anywhere a sound file does. While a
screen shows that movie, the emitter [keeps to its
picture](ui-movies.md#sound-from-a-place-in-the-world).

## Emitters

Every sound comes from an entity with an `AudioEmitter`. The emitter says what
it plays and how; an event says when.

| Field | What it does |
|---|---|
| `clip` | The sound it plays: a sound file, or a [movie](ui-movies.md#sound-from-a-place-in-the-world) for its sound. |
| `bus` | The bus it plays on, by name: `SFX`, `Music`, `UI`, or one of your own. |
| `volume` | Its own volume, from 0 to 1, on top of the bus's. A change reaches sounds already playing. |
| `maxConcurrentSounds` | How many of its sounds play at once. |
| `whenFull` | What a request does when that many are already playing. See below. |
| `maxQueuedRequests` | How many requests wait when `whenFull` is `Queue`. |
| `options` | Which of `Looping`, `IgnoresWorldPause` and `Doppler` are on. See below. |
| `space` | `InEar`, played as it is, `InWorld`, heard from where the entity is, or `Simulated`, heard from there as sound carries through air. See [Sounds in the world](#sounds-in-the-world). |

### Options

An emitter's `options` are all off until you turn them on:

| Option | What it does |
|---|---|
| `Looping` | Its sound starts again from the beginning when it ends. |
| `IgnoresWorldPause` | It plays on while its world is paused. |
| `Doppler` | Its pitch changes as it moves past the player. Only for `InWorld` emitters; a `Simulated` one always has it. See [Doppler](#doppler). |

Tick them in the inspector, or set them from code:

```cpp
emitter.options.Set(Assisi::Runtime::EmitterOption::Looping);
```

`Reset` turns one off, `Flip` switches it, and `Has` says whether it is on.

### When an emitter is full

| `whenFull` | A request to an emitter already playing its maximum... |
|---|---|
| `Drop` | is dropped. |
| `Queue` | waits for a sound to end, up to `maxQueuedRequests`. Past that, it is dropped. |
| `ReplaceOldest` | fades out the sound that started first, and plays. |
| `ReplaceNewest` | fades out the sound that started last, and plays. |

A sound that is replaced fades out over a hundredth of a second rather than
cutting off, so for that moment the old and new sounds overlap. With
`maxConcurrentSounds` at 1, either `Replace` restarts the sound.

A request that arrives before the emitter's clip has finished loading waits like
a queued one, up to `maxQueuedRequests`.

## Sounds in the world

An emitter's `space` says how the player hears it:

| `space` | For | What the player hears |
|---|---|---|
| `InEar` | Music, narration, the UI's sounds. | The clip as it is written, the same wherever the player is. |
| `InWorld` | Anything that is somewhere: a door, a footstep, an engine. | The clip from the entity's direction. |
| `Simulated` | Anything heard from far away: a gunshot, thunder, a distant engine. | As `InWorld`, but late and duller with distance. See [Simulated sounds](#simulated-sounds). |

One level can use all three at once.

An `InWorld` sound to the player's right is louder on the right, and moves
from speaker to speaker as the player turns or the entity moves. With surround
speakers, one behind the player is heard from behind; with two, only left and
right can be told apart. Within a metre of the player it comes from all around.
The clip's left and right channels are heard as one, so a mono file loses
nothing.

The entity needs a `Transform`. It can be the child of another through a
`Parent`: a horn on a car is heard from wherever the car takes it.

### Fading with distance

An `InWorld` sound is quieter the further it is from the player. Three fields of
the emitter say how:

| Field | What it does |
|---|---|
| `minDistance` | How near the player it is at full volume, in metres. Closer than this it gets no louder. 1 by default. |
| `maxDistance` | How far from the player it is silent, in metres. 100 by default. |
| `falloff` | How it fades between the two: `Natural` or `Linear`. |

- **`Natural`** fades as sounds do in air: quickly at first, about half as loud
  each time the distance doubles, then slowly down to silence. The default.
- **`Linear`** fades by the same amount every metre, so it stays loud for most of
  the way. Use it when the player should hear something clearly until they leave
  its area, such as a radio in a room.

With `Natural`, `minDistance` also says how big the sound is. A larger one makes
it louder everywhere: about 1 for a voice, 10 or more for an engine.

These fields show in the inspector only while they do something: none of them for
an `InEar` emitter, and no `falloff` for a `Simulated` one, which is always
`Natural`.

### Facing the player

Some sounds are aimed: a person talking is loudest from the front, and quieter
from behind. Set the emitter's `rearVolume` to say how much quieter.

| Field | What it does |
|---|---|
| `rearVolume` | How loud it is from directly behind, from 0 (silent) to 1 (as loud as the front). 1 by default, which is the same all round. |

- The front is the entity's −Z axis, the way a camera looks. To aim the sound
  another way, put the emitter on a child entity and turn that.
- The volume changes smoothly from front to back, with the sides halfway. At a
  `rearVolume` of 0.4, which suits a voice, the sides are at 0.7.
- It applies on top of the fading with distance.
- Within a metre of the player it wears off, so walking through an emitter
  doesn't make its volume jump.

It shows for `InWorld` and `Simulated` emitters.

### Doppler

A siren sounds higher as it drives towards you and lower once it has passed. This
is the **doppler effect**. Turn on an `InWorld` emitter's `Doppler` option to hear
it. A `Simulated` one always has it, whether the option is on or not.

- It works for anything that moves, however it's moved, and when the player moves
  too.
- The pitch changes by an octave at most, up or down.
- Anything faster than sound, 343 metres a second, is taken to have teleported,
  and plays at its normal pitch. So moving an emitter or the player across the
  level makes no squeal, and a rifle bullet has no doppler.

### Simulated sounds

An `InWorld` sound only gets quieter with distance. A real one also changes: a
gunshot close by is a sharp crack, and the same shot a kilometre away is a dull
thump that comes seconds after the flash. Set `space` to `Simulated` for a sound
that should do that.

- **It arrives late.** Sound covers 343 metres a second, so one from 800 metres
  away is heard over two seconds after it is asked for.
- **It is duller the further it comes.** Air takes the high part of a sound away
  first. At 50 metres you hardly notice; at 800 it is most of what you hear.
- **It is muffled behind things.** A hill or a wall between it and the player
  makes it quieter and duller. See [What blocks a sound](#what-blocks-a-sound).
- **It always has [doppler](#doppler) and `Natural` fading.**

There is nothing else to set. Use it for what is heard from far away, and
`InWorld` for the rest: in the open, within 50 metres or so, the two sound nearly
the same.

Four things to know:

- **Raise `maxDistance` and `minDistance`.** A sound is silent past its
  `maxDistance`, which is 100 metres unless you change it. A gunshot heard across
  a valley needs a few thousand, and a `minDistance` of 100 or more to still be
  loud enough there.
- **A stop is late too.** `StopEmitter` takes as long to be heard as the sound
  does, so a burst of fire far away is heard whole. `PauseEmitter` works at once,
  and holds what is still on its way.
- **Sounds on their way are not playing yet.** They don't count towards
  `maxConcurrentSounds`, and `whenFull` is applied as each one arrives. If the
  emitter is destroyed first, they are never heard.
- **In multiplayer, the message has to get there.** If you play the sound from a
  message sent only to nearby players, a player further off never hears it. Send
  it as far as the sound carries.

To hear the difference, play `levels/SoundCheck.alvl` and press a number key. The
first six play the same bang:

| Key | The emitter |
|---|---|
| **1** | `InEar` |
| **2** | `InWorld`, 50 metres away |
| **3** | `Simulated`, 50 metres away |
| **4** | `Simulated`, 200 metres away |
| **5** | `Simulated`, 400 metres away |
| **6** | `Simulated`, 800 metres away |
| **7** | `Simulated`, a waterfall behind the ridge to your right. Press again to stop it. |

### What blocks a sound

A `Simulated` sound with something solid in the way is heard over the top of it or
round its side, whichever is easier. The further it has to bend, the quieter and
duller it is:

- Just behind the edge of something, it sounds almost as it does in the open.
- Well behind it, it is about a quarter as loud and has lost much of its high part.
- It changes smoothly in between. Play `levels/SoundCheck.alvl`, press **7**, and
  walk over the ridge or round its end to hear it.

Anything with a `Collider` that never moves blocks sound: terrain, rocks, walls.
You have nothing to set up for those. Anything with a `RigidBody`, such as a door
or a vehicle, doesn't block, and neither does a trigger.

**Turn it off for thin things.** One tree trunk hardly muffles a sound, but a sound
takes only one bend, so a forest full of them would sound shut in. In the
`collidesWith` of the trunk's `Collider`, untick `Sound`. Do the same for posts,
fences and anything else a sound should pass. See
[Collision channels](physics-channels.md).

The emitter's own `Collider` never blocks it. If an emitter is inside another
solid object, such as a radio in a cabinet, that object does.

### Where the player hears from

The player hears from the level's active [camera](rendering-camera.md), so most
games have nothing to set up.

To hear from somewhere else, give that entity an **`AudioListener`**. A game
whose camera follows the character from behind can put one on the character, so
a sound beside the character is heard as beside them. It hears along the
entity's −Z axis, as a camera looks.

| Field | What it does |
|---|---|
| `isActive` | Whether the player hears from this entity. On by default. |

- An active `AudioListener` is used instead of the camera. With none, the
  camera is used again.
- If two are active, the log warns once and one of them is used. Which one
  depends on the order the entities happen to be stored in, so clear `isActive`
  on every listener but one.
- In multiplayer, every player's blueprint is in every machine's world. If you
  put a listener in it, set `isActive` on this machine's own player and clear it
  on the others, as the first-person template's `PlayerView` system does with
  their cameras. An `AudioListener` is never sent over the network.
- With no listener and no active camera, `InWorld` and `Simulated` sounds play as
  `InEar` ones do.

## Speakers

The player listens in `Stereo` unless the setting is changed:

| Mode | What they hear |
|---|---|
| `Stereo` | Left and right only, whatever the device has. The default. |
| `Surround` | Every speaker of a 5.1 or 7.1 set, and stereo on any other device. |
| `Mono` | Everything the same in both ears, for a player who hears with one ear or wears one earbud. |

The numbers count the speakers. **5.1** is five around the player (front left,
centre, front right and two behind) and one **subwoofer**, which plays only deep
sound. **7.1** adds one on each side.

- `InEar` sounds play from the front left and front right speakers, as their
  files are written.
- Nothing plays from the subwoofer yet.

Change the mode while the game runs, as you change a volume:

```cpp
ctx.settings->Options().speakers = Assisi::Audio::SpeakerMode::Mono;
ctx.settings->ApplyAudio();
ctx.settings->Save();
```

The sound cuts out for a moment as the mode changes. It is saved in
`options.json` as `"mono"`, `"stereo"` or `"surround"`:

```json
{
    "audio": {
        "speakers": "mono"
    }
}
```

### Detecting what a device can play

The engine never picks the mode itself. `DetectSpeakers` tells you the fullest
mode a device looks able to play, and changes nothing. A game can use it to fill
in the setting, or to suggest one:

```cpp
const std::optional<Assisi::Audio::SpeakerMode> detected = ctx.settings->DetectSpeakers(std::nullopt);
if (detected.has_value())
{
    ctx.settings->Options().speakers = *detected;
    ctx.settings->ApplyAudio();
}
```

`std::nullopt` asks about the system's default device; pass a device's `id` to
ask about that one. The answer is empty when the system doesn't say.

It is a guess. The system reports how the device is set up, not what is plugged
in, so a 5.1 receiver set up as stereo in the system's sound settings is
`Stereo`.

## Output devices

The game plays on the system's default device, and follows it when the player
changes it there. To play on another one, list them and choose:

```cpp
for (const Assisi::Audio::DeviceInfo &device : ctx.settings->OutputDevices())
{
    // Show device.name. device.isDefault marks the system's default.
}
```

```cpp
if (!ctx.settings->SetOutputDevice(device.id).has_value())
{
    // It could not be used: the device was unplugged, or would not open.
}
```

- The sound moves at once, after a moment of silence. Everything playing carries
  on.
- `SetOutputDevice(std::nullopt)` goes back to following the system's default.
- `OutputDevice()` gives the chosen device's id, and is empty while the game
  follows the default.
- If the chosen device is unplugged, the game goes back to the default.
- The choice isn't saved: the game starts on the default device each time.

`OutputDevices` and `DetectSpeakers` ask the system, which takes a moment. Call
them when a screen opens, not every frame.

## Playing sounds

A system plays, stops, pauses and resumes an emitter by pushing an
[event](events.md) that names its entity:

```cpp
ctx.events.Push(Assisi::App::PlaySound{.target = door});
```

| Event | What it does |
|---|---|
| `PlaySound` | Plays the emitter's clip, as its `whenFull` says. |
| `StopEmitter` | Fades out everything the emitter is playing and forgets what it has queued. |
| `PauseEmitter` | Fades everything the emitter is playing to silence, where it is. Sounds it starts while paused start silent. |
| `ResumeEmitter` | Fades them back in from where they paused. |

The engine answers them every frame, after the `Ui` phase, so a sound asked for
from any phase plays that frame. A level doesn't have to name a system for it.
An event that names no entity, or an entity with no `AudioEmitter`, logs a
warning and does nothing.

### When sounds end

- **A destroyed emitter's sounds stop.** They fade out as the entity goes. A
  sound meant to outlive its entity, such as an explosion as something is
  destroyed, plays from another entity.
- **A paused world pauses its emitters.** They resume when the world does. An
  emitter with the `IgnoresWorldPause` option, and the default emitter below, play on. An
  emitter you paused with `PauseEmitter` stays paused until you resume it,
  whatever the world does.

## The default emitter

Sounds that belong to no place in the world, such as the UI's, play from one
emitter the scene sets aside for them. Give an entity both an `AudioEmitter`
and a `DefaultEmitter`, and find it from a system with
`Assisi::App::FindDefaultEmitter(ctx.world)`. The default emitter plays on while
its world is paused.

`FindDefaultEmitter` logs a warning and finds nothing when no entity has a
`DefaultEmitter`, when more than one does, or when the one that does has no
`AudioEmitter`.

The `BaseGameplay` blueprint places one, which plays a click on the `UI` bus.

### Sounds from the UI

A button pushes an event with nothing in it, so it cannot name an emitter.
Instead it pushes an event of your game's, and a system of yours answers it and
plays the sound. The pause menu's Resume button works this way:

```xml
<menu_button name="resume" on_click="Game::ResumeRequested">#pause:resume</menu_button>
```

```cpp
if (!ctx.events.Read<ResumeRequested>().empty())
{
    pause->Hide();
    if (const std::optional<Assisi::ECS::Entity> speaker = Assisi::App::FindDefaultEmitter(ctx.world))
    {
        ctx.events.Push(Assisi::App::PlaySound{.target = *speaker});
    }
}
```

The engine plays a sound exactly as its file is written. A sound that starts or
ends at full volume clicks as it starts and stops; give the file a short fade in
and out if it should not.
