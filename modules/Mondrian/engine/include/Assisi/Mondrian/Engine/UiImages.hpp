/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file UiImages.hpp
/// @brief The pictures the UI draws with, in memory: what a renderer uploads,
/// whichever graphics API it uploads through.
///
/// Each holds the display values its file does, marked linear, because the UI
/// blends in display space: decoded to linear when sampled, they would draw too
/// dark.

#include <Assisi/Core/AssetId.hpp>
#include <Assisi/Image/Image.hpp>
#include <Assisi/Mondrian/Font.hpp>

#include <optional>
#include <string_view>

namespace Assisi::Mondrian::Engine
{

/// @brief The image at @p vpath, through the installed asset source; nullopt,
/// logged, when it cannot be loaded.
[[nodiscard]] std::optional<Image::DecodedImage> LoadUiImage(std::string_view vpath);

/// @brief The same for the image @p id names.
[[nodiscard]] std::optional<Image::DecodedImage> LoadUiImage(Core::AssetId id);

/// @brief @p font's atlas, one channel wide; nullopt, logged, for a font with
/// none.
[[nodiscard]] std::optional<Image::DecodedImage> FontAtlasImage(const Font &font);

/// @brief The checkerboard drawn in place of a picture that is missing.
[[nodiscard]] Image::DecodedImage PlaceholderImage();

} // namespace Assisi::Mondrian::Engine
