/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */
#include <Assisi/Audio/AudioDevice.hpp>

#include "AudioContextImpl.hpp"
#include "AudioDeviceTestAccess.hpp"

#include <Assisi/Audio/AudioFormat.hpp>
#include <Assisi/Core/Logger.hpp>

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace Assisi::Audio
{

namespace
{

using Clock = std::chrono::steady_clock;

/// @brief How long a running device may go without calling back before it is
/// treated as lost. Far above any backend's period, so only a device that has
/// really stopped trips it; a stream pinned to a removed device can die without
/// the backend reporting anything, and this is what notices.
constexpr std::chrono::milliseconds kCallbackStallTimeout{2000};

/// @brief How often Update retries the default device while none will open.
constexpr std::chrono::milliseconds kReopenRetryInterval{1000};

using ChannelMap = std::array<ma_channel, kMaxSpeakers>;

/// @brief PulseAudio's PA_CHANNEL_MAP_ALSA, which its header names and miniaudio's
/// does not outside its implementation.
constexpr int kPulseAlsaChannelMap = 1;

/// @brief What each channel of a frame is, in Speaker's order.
constexpr ChannelMap kSpeakerMap{MA_CHANNEL_FRONT_LEFT, MA_CHANNEL_FRONT_RIGHT, MA_CHANNEL_FRONT_CENTER,
                                 MA_CHANNEL_LFE,        MA_CHANNEL_BACK_LEFT,   MA_CHANNEL_BACK_RIGHT,
                                 MA_CHANNEL_SIDE_LEFT,  MA_CHANNEL_SIDE_RIGHT};

/// @brief The same for a 5.1 device that calls its surround pair the sides. Named
/// as the back they would be spread into the front speakers too.
constexpr ChannelMap kSideSurroundMap{MA_CHANNEL_FRONT_LEFT, MA_CHANNEL_FRONT_RIGHT, MA_CHANNEL_FRONT_CENTER,
                                      MA_CHANNEL_LFE,        MA_CHANNEL_SIDE_LEFT,   MA_CHANNEL_SIDE_RIGHT,
                                      MA_CHANNEL_NONE,       MA_CHANNEL_NONE};

} // namespace

struct AudioDevice::Impl
{
    /// Never moved: the backend holds its address and the callback finds this
    /// Impl through it.
    ma_device device{};
    /// Shares the backend, so it outlives the caller's own.
    AudioContext context;
    std::optional<DeviceId> chosen;
    std::string currentName;
    Clock::time_point lastProgress;
    Clock::time_point lastReopenAttempt;
    /// Frames the backend has asked for, so the game thread can see the device
    /// is alive. The only state the audio thread writes.
    std::atomic<std::uint64_t> framesRequested{0};
    std::uint64_t lastSeenFrames = 0;
    /// Read by the audio thread. Written only while the device is stopped;
    /// starting and stopping the device order those writes against the reads.
    AudioRenderer *renderer = nullptr;
    DeviceState state       = DeviceState::Stopped;
    SpeakerMode mode        = SpeakerMode::Stereo;
    /// Read and written as `renderer` is.
    SpeakerLayout layout = SpeakerLayout::Stereo;
    /// Set on a backend thread when the system moves the stream to another
    /// device by itself; Update refreshes the name from it.
    std::atomic<bool> rerouted{false};
    bool deviceInitialised = false;

    explicit Impl(const AudioContext &openedOn) : context(openedOn) {}
    Impl(const Impl &)            = delete;
    Impl &operator=(const Impl &) = delete;
    ~Impl() { CloseBackendDevice(); }

    /// Opens @p id in the layout the mode gives it, or in stereo when that fails.
    [[nodiscard]] std::expected<void, AudioError> OpenBackendDevice(const std::optional<DeviceId> &id);
    [[nodiscard]] bool OpenBackendDeviceAs(const std::optional<DeviceId> &id, SpeakerLayout as, const ChannelMap &map);
    [[nodiscard]] bool HasOnlySideSurrounds() const;
    /// Opens the chosen device again, for a choice or a layout that has changed.
    /// Plays on unless it was stopped, and is Lost when the device will not have it.
    void Reopen();
    void CloseBackendDevice() noexcept;
    [[nodiscard]] bool StartBackendDevice();
    void MarkLost() noexcept;
    void TryReopenOnDefault();
    void RefreshNameAfterReroute();
};

namespace
{

void OnData(ma_device *device, void *output, const void * /*input*/, ma_uint32 frameCount)
{
    AudioDevice::Impl *impl = static_cast<AudioDevice::Impl *>(device->pUserData);
    impl->framesRequested.fetch_add(frameCount, std::memory_order_relaxed);
    if (impl->renderer != nullptr)
    {
        // The backend hands over a zeroed buffer, so a device with no renderer plays silence.
        const std::size_t samples = static_cast<std::size_t>(frameCount) * ChannelsOf(impl->layout);
        impl->renderer->Render(std::span<float>(static_cast<float *>(output), samples), impl->layout);
    }
}

void OnNotification(const ma_device_notification *notification)
{
    if (notification->type == ma_device_notification_type_rerouted)
    {
        AudioDevice::Impl *impl = static_cast<AudioDevice::Impl *>(notification->pDevice->pUserData);
        impl->rerouted.store(true, std::memory_order_relaxed);
    }
}

/// @brief Whether @p id is among the output devices @p context lists now.
bool IsListed(const AudioContext &context, const DeviceId &id)
{
    const std::expected<std::vector<DeviceInfo>, AudioError> outputs = context.ListDevices(DeviceKind::Output);
    if (!outputs.has_value())
    {
        return false;
    }
    for (const DeviceInfo &output : *outputs)
    {
        if (output.id == id)
        {
            return true;
        }
    }
    return false;
}

} // namespace

std::expected<void, AudioError> AudioDevice::Impl::OpenBackendDevice(const std::optional<DeviceId> &id)
{
    // The other modes are the same on every device, so it is not asked.
    const std::uint32_t channels = mode == SpeakerMode::Surround ? OutputChannels(*context.Backend(), id) : 0;
    const SpeakerLayout wanted = LayoutFor(mode, channels);
    bool opened = OpenBackendDeviceAs(id, wanted, kSpeakerMap);
    if (opened && wanted == SpeakerLayout::Surround51 && HasOnlySideSurrounds())
    {
        CloseBackendDevice();
        opened = OpenBackendDeviceAs(id, wanted, kSideSurroundMap);
    }
    if (!opened && ChannelsOf(wanted) != kChannelCount)
    {
        opened = OpenBackendDeviceAs(id, SpeakerLayout::Stereo, kSpeakerMap);
    }
    if (!opened)
    {
        return std::unexpected(AudioError::DeviceInitFailed);
    }
    return {};
}

bool AudioDevice::Impl::HasOnlySideSurrounds() const
{
    const std::span<const ma_channel> native(device.playback.internalChannelMap, device.playback.internalChannels);
    return std::ranges::contains(native, static_cast<ma_channel>(MA_CHANNEL_SIDE_LEFT)) &&
           !std::ranges::contains(native, static_cast<ma_channel>(MA_CHANNEL_BACK_LEFT));
}

bool AudioDevice::Impl::OpenBackendDeviceAs(const std::optional<DeviceId> &id, SpeakerLayout as, const ChannelMap &map)
{
    // The backend takes a mutable pointer and only reads it.
    ChannelMap channelMap = map;

    ma_device_config config     = ma_device_config_init(ma_device_type_playback);
    config.playback.format      = ma_format_f32;
    config.playback.channels    = ChannelsOf(as);
    config.playback.pChannelMap = channelMap.data();
    config.sampleRate           = kSampleRate;
    // PulseAudio's streams are otherwise laid out as AIFF files are, whose six
    // channels have no subwoofer and no left or right surround.
    config.pulse.channelMap = kPulseAlsaChannelMap;
    config.dataCallback         = OnData;
    config.notificationCallback = OnNotification;
    config.pUserData            = this;

    ma_device_id backendId{};
    if (id.has_value())
    {
        backendId              = ToMaDeviceId(*id);
        config.playback.pDeviceID = &backendId;
    }

    if (ma_device_init(&context.Backend()->context, &config, &device) != MA_SUCCESS)
    {
        return false;
    }
    deviceInitialised = true;
    currentName       = device.playback.name;
    layout            = as;
    return true;
}

void AudioDevice::Impl::Reopen()
{
    const bool plays = state != DeviceState::Stopped;
    CloseBackendDevice();
    if (!OpenBackendDevice(chosen).has_value() || (plays && !StartBackendDevice()))
    {
        MarkLost();
        return;
    }
    if (plays)
    {
        state = DeviceState::Running;
    }
}

void AudioDevice::Impl::CloseBackendDevice() noexcept
{
    if (deviceInitialised)
    {
        ma_device_uninit(&device);
        deviceInitialised = false;
    }
}

bool AudioDevice::Impl::StartBackendDevice()
{
    lastSeenFrames = framesRequested.load(std::memory_order_relaxed);
    lastProgress   = Clock::now();
    return ma_device_start(&device) == MA_SUCCESS;
}

void AudioDevice::Impl::MarkLost() noexcept
{
    state = DeviceState::Lost;
}

void AudioDevice::Impl::TryReopenOnDefault()
{
    const Clock::time_point now = Clock::now();
    if (now - lastReopenAttempt < kReopenRetryInterval)
    {
        return;
    }
    lastReopenAttempt = now;

    CloseBackendDevice();
    chosen.reset();
    const std::expected<void, AudioError> opened = OpenBackendDevice(std::nullopt);
    if (!opened.has_value())
    {
        Core::Log::Warn("Audio output lost and the default device would not open: {}", ToString(opened.error()));
        return;
    }
    if (!StartBackendDevice())
    {
        Core::Log::Warn("Audio output lost and the default device would not start");
        return;
    }
    state = DeviceState::Running;
    Core::Log::Warn("Audio output lost; now playing on {}", currentName);
}

void AudioDevice::Impl::RefreshNameAfterReroute()
{
    ma_device_info info{};
    if (ma_device_get_info(&device, ma_device_type_playback, &info) != MA_SUCCESS)
    {
        return;
    }
    currentName = info.name;
    Core::Log::Info("Audio output moved by the system to {}", currentName);

    // The backend goes on converting to the new device from the old one's layout.
    if (LayoutFor(mode, HardwareChannels(info)) != layout)
    {
        Reopen();
        Core::Log::Info("Audio output now in {}", ToString(layout));
    }
}

AudioDevice::AudioDevice(std::unique_ptr<Impl> impl) noexcept : _impl(std::move(impl)) {}
AudioDevice::AudioDevice(AudioDevice &&) noexcept            = default;
AudioDevice &AudioDevice::operator=(AudioDevice &&) noexcept = default;
AudioDevice::~AudioDevice()                                  = default;

std::expected<AudioDevice, AudioError> AudioDevice::Open(const AudioContext &context, std::optional<DeviceId> chosen,
                                                         SpeakerMode mode)
{
    // Checked first because a device that disappeared since it was listed can
    // fail inside the backend in ways it does not report cleanly.
    if (chosen.has_value() && !IsListed(context, *chosen))
    {
        Core::Log::Warn("The chosen audio output is no longer available; opening the default device");
        chosen.reset();
    }

    std::unique_ptr<Impl> impl = std::make_unique<Impl>(context);
    impl->chosen               = chosen;
    impl->mode                 = mode;
    const std::expected<void, AudioError> opened = impl->OpenBackendDevice(chosen);
    if (!opened.has_value())
    {
        return std::unexpected(opened.error());
    }
    return AudioDevice(std::move(impl));
}

std::expected<void, AudioError> AudioDevice::Start(AudioRenderer &renderer)
{
    if (_impl->state == DeviceState::Running)
    {
        return std::unexpected(AudioError::AlreadyStarted);
    }
    if (_impl->state == DeviceState::Lost)
    {
        // Nothing is playing; the reopen in Update resumes this renderer.
        _impl->renderer = &renderer;
        return {};
    }

    _impl->renderer = &renderer;
    if (!_impl->StartBackendDevice())
    {
        _impl->MarkLost();
        return std::unexpected(AudioError::DeviceStartFailed);
    }
    _impl->state = DeviceState::Running;
    return {};
}

void AudioDevice::Stop() noexcept
{
    if (_impl->state == DeviceState::Stopped)
    {
        return;
    }
    if (_impl->deviceInitialised)
    {
        ma_device_stop(&_impl->device);
    }
    _impl->renderer = nullptr;
    _impl->state    = DeviceState::Stopped;
}

void AudioDevice::Update()
{
    if (_impl->rerouted.exchange(false, std::memory_order_relaxed) && _impl->deviceInitialised)
    {
        _impl->RefreshNameAfterReroute();
    }

    if (_impl->state == DeviceState::Running)
    {
        const Clock::time_point now = Clock::now();
        const std::uint64_t frames  = _impl->framesRequested.load(std::memory_order_relaxed);
        if (frames != _impl->lastSeenFrames)
        {
            _impl->lastSeenFrames = frames;
            _impl->lastProgress   = now;
        }

        const bool backendStopped = ma_device_get_state(&_impl->device) != ma_device_state_started;
        const bool stalled        = now - _impl->lastProgress > kCallbackStallTimeout;
        if (backendStopped || stalled)
        {
            _impl->MarkLost();
        }
    }

    if (_impl->state == DeviceState::Lost)
    {
        _impl->TryReopenOnDefault();
    }
}

void AudioDevice::SetSpeakerMode(SpeakerMode mode)
{
    if (mode == _impl->mode)
    {
        return;
    }
    _impl->mode = mode;
    // A lost device takes the mode up when Update reopens it.
    if (_impl->state != DeviceState::Lost)
    {
        _impl->Reopen();
    }
}

std::expected<void, AudioError> AudioDevice::PlayOn(const std::optional<DeviceId> &chosen)
{
    if (chosen == _impl->chosen)
    {
        return {};
    }
    if (chosen.has_value() && !IsListed(_impl->context, *chosen))
    {
        return std::unexpected(AudioError::UnknownDevice);
    }
    _impl->chosen = chosen;
    _impl->Reopen();
    if (_impl->state == DeviceState::Lost)
    {
        return std::unexpected(AudioError::DeviceInitFailed);
    }
    Core::Log::Info("Audio output is now {}, in {}", _impl->currentName, ToString(_impl->layout));
    return {};
}

SpeakerMode AudioDevice::Mode() const noexcept
{
    return _impl->mode;
}

SpeakerLayout AudioDevice::Layout() const noexcept
{
    return _impl->layout;
}

DeviceState AudioDevice::State() const noexcept
{
    return _impl->state;
}

std::optional<DeviceId> AudioDevice::ChosenDevice() const noexcept
{
    return _impl->chosen;
}

std::string_view AudioDevice::CurrentDeviceName() const noexcept
{
    return _impl->currentName;
}

void AudioDeviceTestAccess::MarkLost(AudioDevice &device)
{
    device._impl->MarkLost();
}

std::uint64_t AudioDeviceTestAccess::FramesRequested(const AudioDevice &device)
{
    return device._impl->framesRequested.load(std::memory_order_relaxed);
}

} // namespace Assisi::Audio
