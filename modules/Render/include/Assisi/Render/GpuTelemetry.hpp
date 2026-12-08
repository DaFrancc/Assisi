/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#pragma once

/// @file GpuTelemetry.hpp
/// @brief Optional GPU hardware telemetry (clocks, power, util, temp) for NVIDIA and AMD cards.

#include <cstdint>
#include <memory>
#include <string>

namespace Assisi::Render
{

/// A snapshot of GPU hardware telemetry. Every numeric field is 0 and `valid`
/// is false when telemetry is unavailable (neither NVML nor amdgpu's files are
/// there, such as an AMD card on Windows) — always check `valid` before displaying.
struct GpuTelemetrySample
{
    bool valid           = false;
    uint64_t sequence        = 0;        ///< Increments on each fresh driver query; lets callers detect new samples (Poll() is throttled).
    std::string name;                   ///< e.g. "NVIDIA GeForce RTX 3070" or "AMD Radeon RX 9070 XT".
    uint32_t coreClockMhz    = 0;        ///< Graphics clock.
    uint32_t memClockMhz     = 0;        ///< Memory clock as the driver reports it; NVIDIA and AMD count GDDR differently, so compare only within a vendor.
    uint32_t gpuUtilPct      = 0;        ///< % of the last window the GPU was busy.
    uint32_t memUtilPct      = 0;        ///< % of the last window memory was being read/written.
    bool powerSupported  = false;        ///< False when this GPU reports no power draw (common on laptops); show N/A, not 0.
    double powerWatts      = 0.0;        ///< Board power draw (only meaningful when powerSupported).
    double powerLimitWatts = 0.0;        ///< Enforced power limit, for context.
    uint32_t temperatureC    = 0;
    uint64_t memUsedBytes    = 0;
    uint64_t memTotalBytes   = 0;
};

/// Polls GPU telemetry from NVIDIA's NVML, loaded at run time so there is no
/// build- or link-time dependency on it, or, where NVML is absent, from the files
/// Linux's amdgpu driver keeps for AMD cards (see AmdgpuTelemetry). Other systems
/// report an invalid sample. The blocking driver queries run on a background
/// thread spun up on the first Poll(), so an app that never opens the telemetry
/// overlay never pays NVML's ~100ms init cost, and even the init happens off the
/// main thread. Poll() itself just returns the latest sample the worker has
/// published — it never touches the driver and never blocks.
class GpuTelemetry
{
public:
    GpuTelemetry();
    ~GpuTelemetry();
    GpuTelemetry(const GpuTelemetry &)            = delete;
    GpuTelemetry &operator=(const GpuTelemetry &) = delete;

    /// The latest sample the background worker has published — never touches the
    /// driver, never blocks. The first call spins the worker up (and with it the
    /// driver init); the worker re-queries on its own throttle interval. The
    /// reference stays valid until the next Poll().
    const GpuTelemetrySample &Poll();

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

} // namespace Assisi::Render
