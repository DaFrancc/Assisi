# Start-up screens

Starting a game takes time: its shaders are prepared and its first level is
loaded. The first launch on a computer is the slowest, because the graphics
driver compiles every shader then. **Start-up screens** are what the player
sees meanwhile. There are three kinds, shown in this order:

1. **Launch screens** float on the desktop, with no window around them. The
   first one appears a moment after the player starts the game, before the
   game's own window exists.
2. **Splash screens** fill the game's window once it opens. This is where
   logos usually go. The level loads behind them.
3. The **loading screen** follows the splash screens if the level still isn't
   ready. A level that is ready is shown at once, without it.

The first level starts loading as soon as the game starts, before its window
exists. While a launch screen is up, the level's models and textures also load
at the same time as the shaders are prepared. Without one they wait for the
shaders, so a game with a heavy first level should have a launch screen.

A new game shows the Assisi logo as a launch screen and as a splash screen,
and has no loading screen. You can replace either, remove them, or add more.

Between the two, the last launch screen **grows into the game's window**: petals
open from behind it, one after another, and swell until they cover the display.
You can have [a movie of your own](#using-a-movie-for-the-transition) play there
instead.

## Listing them

The screens are listed in `assets/config/splash.json`:

```json
{
  "version": 1,
  "type": "SplashConfig",
  "launchScreens": [
    { "file": "splash/Launch.amdn", "seconds": 1.5 }
  ],
  "splashScreens": [
    { "file": "splash/studio.png", "seconds": 2.5 },
    { "file": "splash/assisi.png", "seconds": 2.5 }
  ],
  "loadingScreen": "ui/Loading.amdn",
  "transition": "",
  "background": [0.0, 0.0, 0.0, 1.0]
}
```

| Setting | What it does |
|---|---|
| `launchScreens` | The launch screens, in order. An empty list (`[]`) opens the game's window straight away. |
| `splashScreens` | The splash screens, in order. |
| `loadingScreen` | The loading screen, which must be an `.amdn` file. `""` means none: the game goes from the last splash screen to the level, even if the level is still loading. |
| `background` | The colour behind the splash screens: red, green, blue, alpha, from 0 to 1. |
| `transition` | A movie to play between the launch screen and the game's window. `""` means the petals. See [Using a movie for the transition](#using-a-movie-for-the-transition). |
| `growSeconds` | How long the petals take to cover the display. `0` turns them off. `1.8` if you leave it out. |
| `growEdge` | The colour of the petals' edges. The petals themselves are `background`. |
| `messages` | The words a screen can show about what the game is doing. See [Showing what the game is doing](#showing-what-the-game-is-doing). |
| `shaderNames` | What the player is told each shader is. See [Changing the words](#changing-the-words). |

Each launch and splash screen has these settings:

| Setting | What it does |
|---|---|
| `file` | A picture, a [movie](ui-movies.md), or an `.amdn` screen. |
| `seconds` | How long it is shown. If you leave it out, a movie is shown for as long as it lasts, and anything else for `2` seconds. |
| `loop` | For a movie, whether it starts over when it ends before its time is up. `false` if you leave it out: it plays once and stays on its last picture. |

The last launch screen stays longer than its `seconds` if the game isn't ready
to open its window yet.

A splash screen fades in and out. The player can press any key or mouse button
to go on to the next one. Launch screens can't be skipped.

A file that can't be loaded is passed over, and the log says why.

To turn everything off, delete `splash.json` and `splash.json.aast`.

## Growing into the window

The game's window opens **maximized** when the launch screen grows into it. The
petals start as soon as the last launch screen has had its `seconds` and the
game is ready. Once they cover the display, the window gets its title bar and
the first splash screen fades in, with the petals' edges still spreading over
it for a moment.

The petals have the splash screens' `background` colour, so a launch screen with
a panel of that same colour looks like it is opening up.

With `growSeconds` at `0` and no `transition`, the window simply opens at the size
in [`game.json`](game-settings.md). The same happens without any launch screen,
and on a desktop that can't show what is behind a window, which includes every
Linux desktop that runs X11 instead of Wayland.

## Using a picture

A launch screen made of a picture is as large as the picture, one pixel of it
per pixel of the desktop. Where the picture is see-through, the desktop shows
through, so a logo can have any shape. A few desktops can't do that, and show
black there instead.

On Wayland, clicks go through a launch screen to whatever is behind it, so the
player can go on using the computer while the game starts.

A splash screen made of a picture is shown in the middle of the window at its
natural size, and smaller if it doesn't fit. See
[Images](ui-images.md) for how large that is.

## Using a movie

A GIF, an animated WebP, a video, or an [`.amov`](ui-movies.md) that joins one of
them to a sound can be a launch screen or a splash screen. Name it as the `file`:

```json
"launchScreens": [
  { "file": "splash/spinner.webp", "seconds": 1.5, "loop": true }
],
"splashScreens": [
  { "file": "splash/studio.amov" },
  { "file": "splash/assisi.png", "seconds": 2.5 }
]
```

- Give a launch screen `"loop": true` if it should keep moving until the game is
  ready. The last one is often up for longer than its `seconds`.
- A GIF or a WebP is as large as a picture would be, and can be see-through, so it
  works well as a launch screen. A video can't be see-through. As a splash screen,
  a video fills the window.
- A movie's sound plays on the Music [bus](audio.md), at the volume the player
  chose.
- `loop` only does something for a movie named here. A movie inside an `.amdn`
  screen always starts over.

## Using a movie for the transition

`transition` names a movie to play instead of the petals:

```json
"transition": "splash/open.webp"
```

It plays once, with its sound, over the last launch screen. It is scaled to cover
the whole display, so its edges are cut off on a display of another shape. When it
ends, the game's window gets its title bar and the movie's last picture fades out
over the first splash screen.

What suits it best is an **animated WebP** that starts out see-through and ends
with every pixel covered. The launch screen and the desktop show through until the
movie covers them, and a last picture with see-through parts would let them vanish
all at once. A GIF works too, with hard edges, since its pixels are either
see-through or not. A video, which can't be see-through, fades in first.

A file that isn't a movie, or doesn't load, is reported in the log, and the petals
grow instead. The desktops that show no petals show no transition either.

## Using a screen

An `.amdn` file can hold anything the [user interface](user-interface.md) can
draw: several pictures, text, a coloured panel. This is the launch screen a new
game comes with, `assets/splash/Launch.amdn`:

```xml
<screen width="440" height="364" padding="28" gap="20" direction="column"
        align="center center" background="#14161c"
        corner_radius="24" corner_style="rounded">

  <image name="logo" texture="splash/assisi.png" width="384" height="205" />
  <text name="message" text_size="16" text_color="#c9cfdf">{StartupStatus.message}</text>

  <column width="384" gap="10" align="center center">
    <!-- As tall with no words in it as with some, so that nothing moves. -->
    <row height="18" align="center center">
      <text name="detail" text_size="13" text_color="#8089a3">{StartupStatus.detail}</text>
    </row>
    <row name="bar" width="384" height="4" corner_radius="2" background="#262a36">
      <row width="{StartupStatus.progress}%" height="4" corner_radius="2" background="#d4b06b" />
      <!-- Crosses the bar over and over, so that it moves while the progress stands still. -->
      <row width="30%" height="4" background="#ffffff38" float="true" float_target="parent"
           float_clip="true" float_offset="{StartupStatus.sweep}%" />
    </row>
  </column>
</screen>
```

- For a launch screen, **`width` and `height` on `<screen>` are the size of the
  window**. One UI pixel is one pixel of the desktop here, not a share of the
  screen's height as it is in the game.
- For a splash screen or a loading screen, leave them out, so that the screen
  fills the game's window.

There is no level yet while these screens are up. So systems a screen asks for
with `needs` don't run, and it can't show values from the world.

## Showing what the game is doing

On a first launch the shaders can take many seconds. A screen that shows nothing
new for that long looks frozen, so every start-up screen can show what the game
is working on. These values go in a screen like any other
[binding](ui-bindings.md):

| Binding | What it shows |
|---|---|
| `{StartupStatus.message}` | The step the game is at, such as `Preparing graphics`. |
| `{StartupStatus.detail}` | One thing being worked on right now, such as `Compiling shaders: Volumetric Clouds (12 of 20)`. When there are several, each is shown for a moment in turn. |
| `{StartupStatus.progress}` | How much of the start is done, from 0 to 100. Half of it is the graphics and half the level. |
| `{StartupStatus.graphicsProgress}` | How much of the graphics is done, from 0 to 100. |
| `{StartupStatus.levelProgress}` | How much of the level is loaded, from 0 to 100. |
| `{StartupStatus.sweep}` | A position that crosses from left to right over and over, for a `float_offset`. |
| `{StartupStatus.log}` | The newest line of the game's log. Handy while you develop. |

The launch screen above uses `message`, `detail`, `progress` and `sweep`. Leave
out any you don't want.

### A progress bar

A bar is a row inside another row, with a width that follows the progress:

```xml
<row width="384" height="4" background="#262a36">
  <row width="{StartupStatus.progress}%" height="4" background="#d4b06b" />
</row>
```

The graphics and the level are worked on at the same time. To show a bar for
each, use two rows like this one, with `graphicsProgress` in the first and
`levelProgress` in the second.

Progress is a rough guide. It never goes back, but it can stand still for a few
seconds while the last shaders compile. That is what `sweep` is for: the light
part that keeps crossing the bar in the launch screen shows that the game is
still running.

### Changing the words

The words are in `splash.json`. Write only the ones you want to change:

```json
"messages": {
  "graphics": "Painting the scenery",
  "levelAssets": "Unpacking ({done} of {total})"
},
"shaderNames": [
  { "shader": "clouds", "name": "Fluffy Clouds" },
  { "shader": "other", "name": "Magic" }
]
```

| Message | Where it is shown | When |
|---|---|---|
| `starting` | `message` | At the very start. |
| `graphics` | `message` | While the graphics are made ready. |
| `level` | `message` | After that, until the level is shown. |
| `graphicsCard` | `detail` | While the graphics card starts up. A laptop's can take over a second to wake. |
| `shaders` | `detail` | While shaders compile. |
| `levelFile` | `detail` | While the level's file is read. |
| `levelPhysics` | `detail` | While everything solid in the level is built. |
| `levelAssets` | `detail` | While the level's models and textures load. |
| `levelGround` | `detail` | When only the level's ground is still being built. |
| `ready` | `detail` | When everything is done and the screens are still playing. |

In `shaders` and `levelAssets`, `{done}` and `{total}` become the counts. In
`shaders`, `{part}` becomes the name of what is being compiled.

The engine has a name for most shaders, such as `Sky and Atmosphere`, and calls
the rest `Visual Effects`. In `shaderNames`, `shader` is the name the shader has in the
log, in the line that starts with `built the scene's pipelines`. `other` stands
for every shader without a name.

## When they are left out

The editor, a dedicated server and a benchmark show no start-up screens. A
computer without OpenGL 4.3 skips the launch screens and shows the rest.

## If your code runs before the level

A class of your own based on `GameApp` has its `OnUpdate` called while the
start-up screens are up, when there is no world yet. Check `HasMainWorld()`
before you call `MainWorld()`. Systems need no check: they only run in a world.
