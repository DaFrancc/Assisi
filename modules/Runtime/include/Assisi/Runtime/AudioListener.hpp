/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file AudioListener.hpp
/// @brief The entity a world's sounds are heard from.

#include <Assisi/Core/Reflect/Annotations.hpp>

namespace Assisi::Runtime
{

/// @brief Hears the world's InWorld emitters from its entity, facing along the
///        entity's -Z.
///
/// Only for hearing from somewhere other than the view, such as a character the
/// camera follows from behind: a world with no active listener is heard from
/// its active camera. The entity needs a Transform; one without is passed over.
///
/// One listener is heard from at a time. When more than one is active the first
/// found is, which depends on entity order, and App warns.
///
/// Not replicable, as Camera is not: where a machine hears from is its own.
ACOMP()
struct AudioListener
{
    AFIELD() bool isActive = true;
};

} // namespace Assisi::Runtime
