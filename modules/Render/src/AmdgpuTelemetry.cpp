/* Copyright (c) 2026 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/Render/AmdgpuTelemetry.hpp>

#include <Assisi/Core/Format.hpp>

#include <charconv>
#include <fstream>
#include <optional>
#include <string_view>
#include <system_error>

namespace
{
namespace fs = std::filesystem;

constexpr uint32_t kAmdVendorId = 0x1002; ///< PCI vendor id the kernel writes to device/vendor for AMD cards.
constexpr int kDecimal = 10;
constexpr int kHex = 16;
constexpr uint64_t kUnscaled = 1;           ///< Files already in the sample's unit: percent and bytes.
constexpr uint64_t kMicroPerUnit = 1000000; ///< power1_* are in microwatts and freqN_input in hertz.
constexpr uint64_t kMilliPerUnit = 1000;    ///< tempN_input is in thousandths of a degree.
constexpr std::string_view kHexPrefix = "0x";
constexpr std::string_view kBlank = " \t\r";

std::string_view Trim(std::string_view text)
{
    const size_t first = text.find_first_not_of(kBlank);
    if (first == std::string_view::npos)
    {
        return {};
    }
    const size_t last = text.find_last_not_of(kBlank);
    return text.substr(first, last - first + 1);
}

std::optional<uint64_t> ParseUnsigned(std::string_view text, int base)
{
    text = Trim(text);
    if (base == kHex && text.starts_with(kHexPrefix))
    {
        text.remove_prefix(kHexPrefix.size());
    }
    uint64_t value = 0;
    const std::from_chars_result result = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (result.ec != std::errc{} || result.ptr == text.data())
    {
        return std::nullopt;
    }
    return value;
}

/// The number on the first line of a sysfs file; sysfs keeps one value per file.
std::optional<uint64_t> ReadUnsigned(const fs::path &file, int base)
{
    std::ifstream in(file);
    std::string line;
    if (!std::getline(in, line))
    {
        return std::nullopt;
    }
    return ParseUnsigned(line, base);
}

template <typename T> void ReadScaled(const fs::path &file, uint64_t perUnit, T &out)
{
    if (const std::optional<uint64_t> value = ReadUnsigned(file, kDecimal))
    {
        out = static_cast<T>(*value / perUnit);
    }
}

void ReadWatts(const fs::path &file, double &out)
{
    if (const std::optional<uint64_t> value = ReadUnsigned(file, kDecimal))
    {
        out = static_cast<double>(*value) / static_cast<double>(kMicroPerUnit);
    }
}

/// A DRM card folder is "card" and digits; "card1-DP-1" and the like are its connectors.
bool IsCardFolder(const std::string &name)
{
    constexpr std::string_view kPrefix = "card";
    if (!name.starts_with(kPrefix) || name.size() == kPrefix.size())
    {
        return false;
    }
    return name.find_first_not_of("0123456789", kPrefix.size()) == std::string::npos;
}

/// amdgpu creates exactly one hwmon folder under the card's device folder.
fs::path FindHwmon(const fs::path &device)
{
    std::error_code error;
    for (const fs::directory_entry &entry : fs::directory_iterator(device / "hwmon", error))
    {
        if (entry.path().filename().string().starts_with("hwmon"))
        {
            return entry.path();
        }
    }
    return {};
}

std::string CardName(const fs::path &device, std::span<const fs::path> idsFiles)
{
    const uint32_t deviceId = static_cast<uint32_t>(ReadUnsigned(device / "device", kHex).value_or(0));
    const uint32_t revision = static_cast<uint32_t>(ReadUnsigned(device / "revision", kHex).value_or(0));
    for (const fs::path &idsFile : idsFiles)
    {
        std::ifstream ids(idsFile);
        if (!ids)
        {
            continue;
        }
        std::string name = Assisi::Render::AmdgpuMarketingName(ids, deviceId, revision);
        if (!name.empty())
        {
            return name;
        }
        break;
    }
    return Assisi::Core::Format("AMD Radeon GPU ({:04X}:{:02X})", deviceId, revision);
}
} // namespace

namespace Assisi::Render
{

bool AmdgpuTelemetry::Open(const fs::path &drmRoot, std::span<const fs::path> idsFiles, GpuTelemetrySample &sample)
{
    uint64_t mostVram = 0;
    std::error_code error;
    for (const fs::directory_entry &entry : fs::directory_iterator(drmRoot, error))
    {
        if (!IsCardFolder(entry.path().filename().string()))
        {
            continue;
        }
        const fs::path device = entry.path() / "device";
        if (ReadUnsigned(device / "vendor", kHex) != kAmdVendorId)
        {
            continue;
        }
        // Only amdgpu writes mem_info_vram_total; the older radeon driver's cards lack every file read here.
        const std::optional<uint64_t> vram = ReadUnsigned(device / "mem_info_vram_total", kDecimal);
        if (vram && (_device.empty() || *vram > mostVram))
        {
            _device = device;
            mostVram = *vram;
        }
    }
    if (_device.empty())
    {
        return false;
    }

    _hwmon = FindHwmon(_device);
    if (!_hwmon.empty())
    {
        for (const char *file : {"power1_average", "power1_input"})
        {
            if (fs::exists(_hwmon / file, error))
            {
                _powerFile = _hwmon / file;
                break;
            }
        }
    }
    sample.name = CardName(_device, idsFiles);
    sample.powerSupported = !_powerFile.empty();
    return true;
}

void AmdgpuTelemetry::Query(GpuTelemetrySample &sample) const
{
    ReadScaled(_device / "gpu_busy_percent", kUnscaled, sample.gpuUtilPct);
    ReadScaled(_device / "mem_busy_percent", kUnscaled, sample.memUtilPct);
    ReadScaled(_device / "mem_info_vram_used", kUnscaled, sample.memUsedBytes);
    ReadScaled(_device / "mem_info_vram_total", kUnscaled, sample.memTotalBytes);
    if (_hwmon.empty())
    {
        return;
    }
    // freq1 is the shader clock and freq2 the memory clock; temp1 is the edge sensor,
    // the reading closest to the single GPU temperature NVIDIA reports.
    ReadScaled(_hwmon / "freq1_input", kMicroPerUnit, sample.coreClockMhz);
    ReadScaled(_hwmon / "freq2_input", kMicroPerUnit, sample.memClockMhz);
    ReadScaled(_hwmon / "temp1_input", kMilliPerUnit, sample.temperatureC);
    if (!_powerFile.empty())
    {
        ReadWatts(_powerFile, sample.powerWatts);
    }
    ReadWatts(_hwmon / "power1_cap", sample.powerLimitWatts);
}

std::string AmdgpuMarketingName(std::istream &ids, uint32_t deviceId, uint32_t revision)
{
    // Each entry is "device, revision, name" with the ids in hex, e.g. "7550,\tC0,\tAMD Radeon RX 9070 XT".
    // Comment lines start with '#', and the version line has no commas.
    std::string line;
    while (std::getline(ids, line))
    {
        if (line.starts_with('#'))
        {
            continue;
        }
        const size_t firstComma = line.find(',');
        if (firstComma == std::string::npos)
        {
            continue;
        }
        const size_t secondComma = line.find(',', firstComma + 1);
        if (secondComma == std::string::npos)
        {
            continue;
        }
        const std::string_view text = line;
        if (ParseUnsigned(text.substr(0, firstComma), kHex) == deviceId &&
            ParseUnsigned(text.substr(firstComma + 1, secondComma - firstComma - 1), kHex) == revision)
        {
            return std::string(Trim(text.substr(secondComma + 1)));
        }
    }
    return {};
}

} // namespace Assisi::Render
