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

A new game shows the Assisi logo as a launch screen and as a splash screen,
and has no loading screen. You can replace either, remove them, or add more.

Between the two, the last launch screen **grows into the game's window**: petals
open from behind it, one after another, and swell until they cover the display.
See [Growing into the window](#growing-into-the-window).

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
  "background": [0.0, 0.0, 0.0, 1.0]
}
```

| Setting | What it does |
|---|---|
| `launchScreens` | The launch screens, in order. An empty list (`[]`) opens the game's window straight away. |
| `splashScreens` | The splash screens, in order. |
| `loadingScreen` | The loading screen, which must be an `.amdn` file. `""` means none: the game goes from the last splash screen to the level, even if the level is still loading. |
| `background` | The colour behind the splash screens: red, green, blue, alpha, from 0 to 1. |
| `growSeconds` | How long the launch screen takes to cover the display as it grows. `0` turns it off. `1.8` if you leave it out. |
| `growEdge` | The colour of the petals' edges. The petals themselves are `background`. |
| `messages` | The words a screen can show about what the game is doing. See [Showing what the game is doing](#showing-what-the-game-is-doing). |

Each launch and splash screen has two settings:

| Setting | What it does |
|---|---|
| `file` | A picture, or an `.amdn` screen. |
| `seconds` | How long it is shown. `2` if you leave it out. |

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

With `growSeconds` at `0` there are no petals, and the window opens at the size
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

## Using a screen

An `.amdn` file can hold anything the [user interface](user-interface.md) can
draw: several pictures, text, a coloured panel. This is the launch screen a new
game comes with, `assets/splash/Launch.amdn`:

```xml
<screen width="440" height="320" padding="28" gap="20" direction="column"
        align="center center" background="#14161c"
        corner_radius="24" corner_style="rounded">

  <image name="logo" texture="splash/assisi.png" width="384" height="205" />
  <text name="message" text_size="16" text_color="#9aa3bd">{StartupStatus.message}</text>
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

Every start-up screen can show two values, written in its text like any other
[binding](ui-bindings.md):

| Binding | What it shows |
|---|---|
| `{StartupStatus.message}` | What the game is doing now, in your words. |
| `{StartupStatus.log}` | The newest line of the game's log. Handy while you develop. |

The words for `message` are in `splash.json`:

```json
"messages": {
  "starting": "Starting",
  "graphics": "Preparing graphics",
  "level": "Loading"
}
```

`graphics` is shown while the driver compiles shaders, so on most launches it
is gone before anyone can read it.

## When they are left out

The editor, a dedicated server and a benchmark show no start-up screens. A
computer without OpenGL 4.3 skips the launch screens and shows the rest.

## If your code runs before the level

A class of your own based on `GameApp` has its `OnUpdate` called while the
start-up screens are up, when there is no world yet. Check `HasMainWorld()`
before you call `MainWorld()`. Systems need no check: they only run in a world.
