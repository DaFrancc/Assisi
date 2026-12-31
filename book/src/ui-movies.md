# Movies

A screen can show moving pictures: a GIF, an animated WebP, or a video with
sound. The engine calls all three **movies**. A movie goes wherever an image
file does, in the `texture` attribute:

```xml
<image texture="ui/clouds.mpg" />
```

It starts from its beginning when it appears on screen, plays over and over,
and stops when nothing on screen shows it.

## Which format to use

| Format | Sound | See-through parts | Good for |
|---|---|---|---|
| `.webp` | From a [second file](#sound-for-a-gif-or-webp) | Yes, including partly see-through | Animated icons and logos, talking portraits |
| `.gif` | From a [second file](#sound-for-a-gif-or-webp) | Yes, but each pixel is fully there or not at all | GIFs you already have |
| `.mpg` | Yes | No | Anything large or long |

A `.webp` or `.gif` keeps every pixel sharp, but takes more disk space and more
work to play as it gets larger. Keep those small, and make a full-screen movie
a `.mpg`.

> **MP4 files don't play.** The usual encoding inside them, H.264, is covered by
> patents that can require a paid licence. Convert them to `.mpg` as below.

## Making a video

A `.mpg` has to hold **MPEG-1** video and, if it has sound, **MP2** sound. The
free program [ffmpeg](https://ffmpeg.org) converts almost any video to that:

```sh
ffmpeg -i clouds.mp4 -vf scale=out_color_matrix=bt601 -c:v mpeg1video -q:v 4 -c:a mp2 clouds.mpg
```

- **`-q:v 4`** is the quality, from 2 (best, largest file) to 31 (worst,
  smallest).
- **`-vf scale=out_color_matrix=bt601`** keeps the colours right. HD videos
  store colours in a different way from MPEG-1, and without this they come out
  slightly wrong.
- **To leave the sound out**, put `-an` in place of `-c:a mp2`.
- **If ffmpeg says the frame rate is not supported**, add `-r 30` before
  `clouds.mpg`. MPEG-1 only allows 23.976, 24, 25, 29.97, 30, 50, 59.94 and 60
  pictures a second.

Then put the file in `assets/`, such as `assets/ui/clouds.mpg`.

## Sound for a GIF or WebP

GIF and WebP files can't hold sound. To give one a sound, put a sound file next
to it with the same name:

```text
assets/ui/face.webp
assets/ui/face.ogg
```

The two are now one movie. You still name only the picture,
`texture="ui/face.webp"`, and the sound plays with it.

- **The sound file** can be an `.ogg`, `.flac` or `.wav`. With more than one, the
  engine uses the first of those three that is there.
- **The pictures decide the length.** A longer sound is cut off where they end,
  and a shorter one is followed by silence, so both start over together.
- **If you add the sound file while the editor is open**, click **Reimport** in
  the asset browser.

## Size and fit

A movie is sized like any picture: as large as its file says, or stretched,
fitted or cropped by `fit` when the element has a size of its own. To fill the
screen behind a menu:

```xml
<image texture="ui/clouds.mpg" width="grow" height="grow" fit="cover" />
```

`tint`, `corner_radius` and the rest of [the image
element](ui-images.md#the-image-element) work too. A sprite sheet can't be cut
from a movie, so `sprite` and `background_image` don't take one.

## Sound

A movie's sound plays on the `Music` [bus](audio.md#buses), so the player's
music volume sets how loud it is. It is heard at the same loudness everywhere,
which suits a menu.

### Sound from a place in the world

A television should be heard from the television. To play a movie's sound
anywhere else, give it to an [emitter](audio.md#emitters): set the `clip` of an
`AudioEmitter` to the movie. For a GIF or WebP, name the picture and not its
sound file. The sound then comes from the emitter and no longer from the `Music`
bus.

For a television whose [screen is in the
world](ui-world.md#a-screen-on-a-surface):

1. Add an `AudioEmitter` to the entity with the `ScreenSurface`, or to a child of
   it.
2. Set its `clip` to the video the screen shows, such as `ui/news.mpg`.
3. Set its `space` to `InWorld`.

It now gets quieter as the player walks away. The emitter needn't be near the
screen, and there can be several: two loudspeakers across the room can both name
the video.

The emitter works as it does for any other sound, with these differences while a
screen shows the video:

- **It starts and stops with the picture.** You don't push `PlaySound`. If you
  stop it with `StopEmitter`, the video goes on in silence, and `PlaySound`
  brings the sound back.
- **It starts where the picture is**, so the two stay together when an emitter
  appears halfway through or is resumed after a pause.
- **It starts over when the picture does**, whether or not `Looping` is on.

An emitter can also play a video no screen is showing, such as the sound of a
news report from a radio. Push `PlaySound`, as for a sound file.

## Choosing a movie from the game

A `texture` bound to a field shows whichever movie or image the field's
`AssetId` names, and changes when the field does:

```xml
<image texture="{Television.channel}" />
```

See [Pictures](ui-bindings.md#pictures).

## Several at once

- **The same movie shown twice** is played once. Both show the same picture at
  the same moment, and its sound is heard once.
- **Different movies** each play on their own.

A movie on a [surface in the world](ui-world.md#a-screen-on-a-surface) plays for
as long as that screen exists, even while the player looks away from it. Every
movie stops while the UI is hidden.

## What it costs

- **Processor:** each playing movie decodes its pictures on a thread of its own,
  so a slow one skips pictures instead of slowing the game down.
- **Memory while it plays:** about five pictures, each four bytes a pixel. At
  1920x1080 that is 40 MB. A video's sound takes 23 MB for each minute.
- **Memory while it doesn't:** the size of its file. The sound of a video that an
  emitter names stays in memory too, as every emitter's clip does.

## When a movie is broken

The cook refuses a movie it can't play and says why:

```text
cook: ui/clouds.mpg: the data is stored in a form this build cannot read (the video is MPEG-2 and must be MPEG-1)
```

If one can't be loaded while the game runs, a checkerboard stands in for it and
the log has an error naming the file. An element without a `width` and `height`
shows nothing instead, because it takes its size from the movie.

## Notices your game has to include

The code that plays these formats is free to use in a game you sell. In return,
two of the licences ask you to ship their notice, for example in your credits
screen:

- **`.webp`:** libwebp, BSD licence: <https://github.com/webmproject/libwebp>
- **`.mpg`:** pl_mpeg by Dominic Szablewski, MIT licence:
  <https://github.com/phoboslab/pl_mpeg>

They are part of every game built with the engine, whether or not it has movies.
