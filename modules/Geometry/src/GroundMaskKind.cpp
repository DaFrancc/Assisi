/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

/// @file GroundMaskKind.cpp
/// @brief Registers the ground mask kind: the format one comes in, and loading a
///        cooked one.

#include <Assisi/Core/AssetKind.hpp>
#include <Assisi/Geometry/GroundMask.hpp>

#include <string>

namespace Assisi::Geometry
{

namespace
{

// Not preferred: a new .png is a texture until its author says otherwise.
[[maybe_unused]] const bool kRegistered = Core::AssetKindRegistry::Instance().Register(Core::MakeAssetKind<GroundMask>(
    std::string{kGroundMaskKindName}, {Core::AssetFormat{.extension = ".png"}}, ReadGroundMask));

} // namespace

} // namespace Assisi::Geometry
