/* Copyright (c) 2026 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <doctest/doctest.h>

#include <Assisi/Render/AmdgpuTelemetry.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

using Assisi::Render::AmdgpuMarketingName;
using Assisi::Render::AmdgpuTelemetry;
using Assisi::Render::GpuTelemetrySample;

namespace
{
constexpr uint64_t kMiB = 1024ull * 1024ull;

/// A made-up /sys/class/drm, removed when the test ends.
class FakeDrm
{
public:
    explicit FakeDrm(const std::string &name) : _root(fs::temp_directory_path() / ("assisi_amdgpu_" + name))
    {
        fs::remove_all(_root);
        fs::create_directories(_root);
    }
    ~FakeDrm() { fs::remove_all(_root); }
    FakeDrm(const FakeDrm &)            = delete;
    FakeDrm &operator=(const FakeDrm &) = delete;

    /// Writes `value` and a newline to `relative`, as sysfs does.
    void Write(const std::string &relative, const std::string &value) const
    {
        const fs::path file = _root / relative;
        fs::create_directories(file.parent_path());
        std::ofstream(file) << value << '\n';
    }

    /// A card folder holding what amdgpu writes for a card with `vramBytes` of VRAM.
    void AddAmdCard(const std::string &card, uint64_t vramBytes) const
    {
        Write(card + "/device/vendor", "0x1002");
        Write(card + "/device/device", "0x7550");
        Write(card + "/device/revision", "0xc0");
        Write(card + "/device/mem_info_vram_total", std::to_string(vramBytes));
    }

    [[nodiscard]] const fs::path &Root() const { return _root; }

private:
    fs::path _root;
};

GpuTelemetrySample OpenAndQuery(const FakeDrm &drm, bool &opened)
{
    GpuTelemetrySample sample;
    AmdgpuTelemetry amdgpu;
    opened = amdgpu.Open(drm.Root(), {}, sample);
    if (opened)
    {
        amdgpu.Query(sample);
    }
    return sample;
}
} // namespace

TEST_CASE("The AMD card with the most VRAM is the one read, and other cards and connectors are passed over")
{
    const FakeDrm drm("pick");
    drm.AddAmdCard("card0", 512 * kMiB);
    drm.AddAmdCard("card1", 16384 * kMiB);
    drm.AddAmdCard("card1-DP-1", 32768 * kMiB);
    drm.Write("card2/device/vendor", "0x10de");
    drm.Write("card2/device/mem_info_vram_total", std::to_string(65536 * kMiB));

    bool opened = false;
    const GpuTelemetrySample sample = OpenAndQuery(drm, opened);
    REQUIRE(opened);
    CHECK(sample.memTotalBytes == 16384 * kMiB);
}

TEST_CASE("amdgpu's readings arrive in the sample's units")
{
    const FakeDrm drm("units");
    drm.AddAmdCard("card0", 16384 * kMiB);
    drm.Write("card0/device/gpu_busy_percent", "87");
    drm.Write("card0/device/mem_busy_percent", "34");
    drm.Write("card0/device/mem_info_vram_used", std::to_string(3000 * kMiB));
    drm.Write("card0/device/hwmon/hwmon4/freq1_input", "2400000000");
    drm.Write("card0/device/hwmon/hwmon4/freq2_input", "1258000000");
    drm.Write("card0/device/hwmon/hwmon4/temp1_input", "61000");
    drm.Write("card0/device/hwmon/hwmon4/power1_average", "245500000");
    drm.Write("card0/device/hwmon/hwmon4/power1_cap", "304000000");

    bool opened = false;
    const GpuTelemetrySample sample = OpenAndQuery(drm, opened);
    REQUIRE(opened);
    CHECK(sample.gpuUtilPct == 87);
    CHECK(sample.memUtilPct == 34);
    CHECK(sample.memUsedBytes == 3000 * kMiB);
    CHECK(sample.coreClockMhz == 2400);
    CHECK(sample.memClockMhz == 1258);
    CHECK(sample.temperatureC == 61);
    CHECK(sample.powerSupported);
    CHECK(sample.powerWatts == doctest::Approx(245.5));
    CHECK(sample.powerLimitWatts == doctest::Approx(304.0));
}

TEST_CASE("A card that reports only instant power is read from that, and one with no power file reports none")
{
    const FakeDrm instant("instant");
    instant.AddAmdCard("card0", 16384 * kMiB);
    instant.Write("card0/device/hwmon/hwmon2/power1_input", "120000000");
    bool opened = false;
    const GpuTelemetrySample withInstant = OpenAndQuery(instant, opened);
    REQUIRE(opened);
    CHECK(withInstant.powerSupported);
    CHECK(withInstant.powerWatts == doctest::Approx(120.0));

    const FakeDrm none("nopower");
    none.AddAmdCard("card0", 16384 * kMiB);
    none.Write("card0/device/hwmon/hwmon2/temp1_input", "40000");
    const GpuTelemetrySample withoutPower = OpenAndQuery(none, opened);
    REQUIRE(opened);
    CHECK_FALSE(withoutPower.powerSupported);
    CHECK(withoutPower.temperatureC == 40);
}

TEST_CASE("Without an amdgpu card there is nothing to open")
{
    GpuTelemetrySample sample;
    AmdgpuTelemetry missingRoot;
    CHECK_FALSE(missingRoot.Open(fs::temp_directory_path() / "assisi_amdgpu_no_such_folder", {}, sample));

    // An AMD card on the older radeon driver has a vendor file but none of amdgpu's.
    const FakeDrm radeon("radeon");
    radeon.Write("card0/device/vendor", "0x1002");
    AmdgpuTelemetry radeonOnly;
    CHECK_FALSE(radeonOnly.Open(radeon.Root(), {}, sample));
}

TEST_CASE("A card is named from libdrm's table by its device and revision")
{
    const std::string table = "# comment, with, commas\n"
                              "1.0.0\n"
                              "7550,\tC0,\tAMD Radeon RX 9070 XT\n"
                              "7550,\tC3,\tAMD Radeon RX 9070\n";
    std::istringstream xt(table);
    CHECK(AmdgpuMarketingName(xt, 0x7550, 0xC0) == "AMD Radeon RX 9070 XT");
    std::istringstream plain(table);
    CHECK(AmdgpuMarketingName(plain, 0x7550, 0xC3) == "AMD Radeon RX 9070");
    std::istringstream unknownRevision(table);
    CHECK(AmdgpuMarketingName(unknownRevision, 0x7550, 0xC1).empty());

    // Open takes the first table that exists, and falls back to the ids when it has no entry.
    const FakeDrm drm("name");
    drm.AddAmdCard("card0", 16384 * kMiB);
    drm.Write("amdgpu.ids", table);
    const std::array<fs::path, 2> idsFiles = {drm.Root() / "missing.ids", drm.Root() / "amdgpu.ids"};
    GpuTelemetrySample named;
    AmdgpuTelemetry withTable;
    REQUIRE(withTable.Open(drm.Root(), idsFiles, named));
    CHECK(named.name == "AMD Radeon RX 9070 XT");

    GpuTelemetrySample unnamed;
    AmdgpuTelemetry withoutTable;
    REQUIRE(withoutTable.Open(drm.Root(), {}, unnamed));
    CHECK(unnamed.name == "AMD Radeon GPU (7550:C0)");
}
