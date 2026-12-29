/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/GroundNoise.hpp>

#include <cstddef>

namespace Assisi::Render
{
namespace
{

constexpr uint32_t kHashX = 0x8DA6B343u;
constexpr uint32_t kHashZ = 0xD8163841u;
constexpr uint32_t kHashMix = 0x5BD1E995u;
constexpr uint32_t kHashShift = 15u;
constexpr uint32_t kHashLow = 0xFFFFu;
constexpr uint32_t kHashHighShift = 16u;

/// Two values from -1 to 1, the same every time for a corner of the cells.
glm::vec2 CornerValues(uint32_t x, uint32_t z)
{
    uint32_t hash = ((x % kGroundNoiseCells) * kHashX) ^ ((z % kGroundNoiseCells) * kHashZ);
    hash = (hash ^ (hash >> kHashShift)) * kHashMix;
    hash ^= hash >> kHashShift;
    const glm::vec2 values(static_cast<float>(hash & kHashLow), static_cast<float>(hash >> kHashHighShift));
    return values / static_cast<float>(kHashLow) * 2.0f - 1.0f;
}

} // namespace

std::vector<glm::vec2> MakeGroundNoise()
{
    std::vector<glm::vec2> noise;
    noise.reserve(static_cast<size_t>(kGroundNoiseSize) * kGroundNoiseSize);
    for (uint32_t z = 0; z < kGroundNoiseSize; ++z)
    {
        for (uint32_t x = 0; x < kGroundNoiseSize; ++x)
        {
            const glm::uvec2 cell(x / kGroundNoiseTexelsPerCell, z / kGroundNoiseTexelsPerCell);
            const glm::uvec2 texel(x % kGroundNoiseTexelsPerCell, z % kGroundNoiseTexelsPerCell);
            const glm::vec2 part = (glm::vec2(texel) + 0.5f) / static_cast<float>(kGroundNoiseTexelsPerCell);
            const glm::vec2 eased = part * part * (3.0f - 2.0f * part);
            const glm::vec2 north = glm::mix(CornerValues(cell.x, cell.y), CornerValues(cell.x + 1u, cell.y), eased.x);
            const glm::vec2 south =
                glm::mix(CornerValues(cell.x, cell.y + 1u), CornerValues(cell.x + 1u, cell.y + 1u), eased.x);
            noise.push_back(glm::mix(north, south, eased.y));
        }
    }
    return noise;
}

nvrhi::TextureHandle CreateGroundNoise(nvrhi::IDevice *device)
{
    // Half floats: every card filters them, which is not so of 16-bit signed.
    nvrhi::TextureDesc desc;
    desc.width = kGroundNoiseSize;
    desc.height = kGroundNoiseSize;
    desc.format = nvrhi::Format::RG16_FLOAT;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.debugName = "GroundNoise";
    nvrhi::TextureHandle texture = device->createTexture(desc);
    if (texture == nullptr)
    {
        return nullptr;
    }
    std::vector<uint32_t> texels;
    texels.reserve(static_cast<size_t>(kGroundNoiseSize) * kGroundNoiseSize);
    for (const glm::vec2 value : MakeGroundNoise())
    {
        texels.push_back(glm::packHalf2x16(value));
    }
    nvrhi::CommandListHandle upload = device->createCommandList();
    upload->open();
    upload->writeTexture(texture, 0, 0, texels.data(), kGroundNoiseSize * sizeof(uint32_t));
    upload->close();
    device->executeCommandList(upload);
    return texture;
}

} // namespace Assisi::Render
