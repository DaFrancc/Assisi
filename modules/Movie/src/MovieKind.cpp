/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file MovieKind.cpp
/// @brief Registers the movie kind: its formats, and reading what a file says
///        of itself. Its pictures are decoded while it plays.

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Movie/Movie.hpp>

#include <string>

namespace Assisi::Movie
{

namespace
{

bool Register()
{
    return Core::AssetKindRegistry::Instance().Register(
        Core::MakeAssetKind<MovieFile>(std::string{kMovieKindName},
                                       {Core::AssetFormat{.extension = ".gif", .preferred = true},
                                        Core::AssetFormat{.extension = ".webp", .preferred = true},
                                        Core::AssetFormat{.extension = ".mpg", .preferred = true}},
                                       ReadMovie));
}

[[maybe_unused]] const bool kRegistered = Register();

} // namespace

} // namespace Assisi::Movie
