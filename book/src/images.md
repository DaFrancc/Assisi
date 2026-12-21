# Reading and writing images

Your game can turn an image file into pixels, and pixels into an image file,
while it runs. Use this for pictures that aren't assets: a drawing the player
made, a picture another player sent, or one to open in a paint program.

Textures that ship with your game don't need any of this. They are assets, and
the engine loads them for you; see [Materials](rendering-materials.md).

The functions are in `Assisi/Image/Codec.hpp`, in the namespace
`Assisi::Image`:

| Function | What it does |
|---|---|
| `Decode(bytes, limit)` | Turns the bytes of an image file into pixels. |
| `Encode(format, pixels, extent)` | Turns pixels into the bytes of an image file. |
| `WriteFile(path, format, pixels, extent)` | Encodes, then writes the file to a path on disk. |

The only format is PNG, `ImageFormat::Png`. A PNG keeps every pixel exactly, so
an image you encode and decode again comes back the same.

## How pixels are stored

Each pixel is four bytes: red, green, blue and alpha, from 0 to 255. An alpha of
0 is see-through and 255 is solid. Pixels run left to right, and rows top to
bottom. An image 64 pixels wide and 32 high is 64 × 32 × 4 = 8192 bytes.

## Example: saving a drawing and loading it back

`Encode` gives you the file's bytes, and `AssetSystem::WriteBinary` saves them
in the player's own folder, next to the game:

```cpp
#include <Assisi/Core/AssetSystem.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/Image/Codec.hpp>

using namespace Assisi;

bool SaveDrawing(const std::vector<uint8_t> &pixels, Image::ImageExtent size)
{
    const std::expected<std::vector<std::byte>, Core::AssetError> png =
        Image::Encode(Image::ImageFormat::Png, pixels, size);
    if (!png)
    {
        Core::Log::Error("The drawing was not encoded: {}", Core::ToString(png.error()));
        return false;
    }
    return Core::AssetSystem::WriteBinary("drawings/face.png", *png).has_value();
}
```

To load it, read the bytes and decode them:

```cpp
std::optional<Image::DecodedImage> LoadDrawing()
{
    const std::expected<std::vector<std::byte>, Core::AssetError> file =
        Core::AssetSystem::ReadUserBinary("drawings/face.png");
    if (!file)
    {
        return std::nullopt;
    }
    std::expected<Image::DecodedImage, Core::AssetError> image = Image::Decode(*file);
    if (!image)
    {
        Core::Log::Error("The drawing was not read: {}", Core::ToString(image.error()));
        return std::nullopt;
    }
    return std::move(*image);
}
```

The result has a `width`, a `height`, and its pixels in `mips[0]`.

`WriteFile` is for a path outside the player's folder, such as one the player
chose to export to. The folder must already exist.

## Images from other players

A file from another player can be broken, or made to do harm. `Decode` never
trusts the file. It gives an error instead of an image:

| Error | What it means |
|---|---|
| `UnsupportedEncoding` | The bytes aren't a PNG. |
| `CorruptAsset` | The file is damaged or cut short. |
| `TooLarge` | The image is wider or taller than the limit. |

A PNG of a few kilobytes can hold an image that fills gigabytes of memory, so
`Decode` checks the size before it decodes anything. The limit is 4096 × 4096
unless you give another. Give the size your game expects:

```cpp
constexpr Image::ImageExtent kFaceSize{.width = 256, .height = 256};
const std::expected<Image::DecodedImage, Core::AssetError> face = Image::Decode(received, kFaceSize);
```

A smaller image still passes, so check `width` and `height` if you need an exact
size.

The limit is about pixels in memory. How many bytes you can send at once is a
separate limit; see
[How large a message can be](multiplayer.md#how-large-a-message-can-be).
