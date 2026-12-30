/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file IndirectDrawInputs.hpp
/// @brief A draw list a compute pass filled, as the passes that draw it take it.

#include <Assisi/Render/DrawItem.hpp>

#include <array>
#include <cstdint>

namespace nvrhi
{
class IBuffer;
}

namespace Assisi::Render
{

/// @brief Instance records and draw commands a cull shader wrote, from a
/// MeshCuller or a PlacedMeshRenderer.
struct IndirectDrawInputs
{
    /// Per-instance records (world matrix + material id), read by the vertex
    /// shader via gl_InstanceIndex (== each command's firstInstance).
    nvrhi::IBuffer *instanceBuffer = nullptr;
    /// DrawIndexedIndirectArguments, whose instanceCount the shader grew. One
    /// nothing joined draws nothing.
    nvrhi::IBuffer *indirectBuffer = nullptr;
    /// The shared GeometryArena's buffers, which every command addresses.
    nvrhi::IBuffer *vertexBuffer = nullptr;
    nvrhi::IBuffer *indexBuffer = nullptr;
    /// Commands in each MeshPipeline's block. The blocks are laid out in that
    /// order, so one starts where those before it end.
    std::array<uint32_t, kMeshPipelineCount> commandCounts{};
    /// Commands in the block after those, which draws impostors' cards.
    uint32_t impostorCommands = 0u;
};

} // namespace Assisi::Render
