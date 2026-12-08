/* Copyright (c) 2026 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file AmdgpuTelemetry.hpp
/// @brief AMD GPU telemetry read from the files Linux's amdgpu driver keeps in sysfs.

#include <Assisi/Render/GpuTelemetry.hpp>

#include <cstdint>
#include <filesystem>
#include <istream>
#include <span>
#include <string>

namespace Assisi::Render
{

/// Reads clocks, load, power, temperature and VRAM for one AMD card from
/// /sys/class/drm/cardN/device and its hwmon folder. Plain file reads, so it
/// needs no vendor library; the paths are parameters so tests can hand it a
/// made-up tree. On a system without that tree, Open() returns false.
class AmdgpuTelemetry
{
public:
    /// Picks the amdgpu card under @p drmRoot with the most VRAM, which is the
    /// discrete card when an integrated one sits beside it, and names it from the
    /// first of @p idsFiles that exists. Returns false when there is no amdgpu card.
    bool Open(const std::filesystem::path &drmRoot, std::span<const std::filesystem::path> idsFiles,
              GpuTelemetrySample &sample);

    /// Reads every metric once into @p sample. A file the card lacks leaves its
    /// field as it was.
    void Query(GpuTelemetrySample &sample) const;

private:
    std::filesystem::path _device;    ///< cardN/device.
    std::filesystem::path _hwmon;     ///< The card's hwmon folder; empty when it has none.
    std::filesystem::path _powerFile; ///< power1_average, else power1_input; empty when it has neither.
};

/// The name libdrm's amdgpu.ids table gives a PCI device id and revision, such
/// as "AMD Radeon RX 9070 XT" for 7550 C0; empty when no line matches both.
std::string AmdgpuMarketingName(std::istream &ids, uint32_t deviceId, uint32_t revision);

} // namespace Assisi::Render
