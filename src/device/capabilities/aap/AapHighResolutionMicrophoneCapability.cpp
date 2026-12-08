// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// Based on the original implementation by Luan Ademi
// License: GPL-3.0

#include "AapHighResolutionMicrophoneCapability.h"

#include "Logger.h"
#include "audio/AacEldDecoder.h"
#include "sdk/aap/enums/AapModelIds.h"
#include "sdk/aap/watchers/AapStemControlStateWatcher.h"
#include <algorithm>
#include "sdk/aap/setters/AapSetMicrophoneOff.h"
#include "sdk/aap/setters/AapSetMicrophoneOn.h"

namespace MagicPodsCore
{
    namespace
    {
        constexpr auto GlobalSettingsContainer = "magicpods";
        constexpr auto EnabledSetting = "aap_mic";
        constexpr auto AgcSetting = "aap_mic_agc";
        constexpr auto GestureSetting = AapStemRouting::MicrophoneGestureSetting;

        unsigned char GestureMask(const std::string& mode)
        {
            return mode == "single" ? 1 : mode == "double" ? 2 : 0;
        }
        constexpr auto KeepActiveSetting = "aap_mic_keep_alive";
    }

    int64_t AapHighResolutionMicrophoneCapability::GetSteadyMilliseconds()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    bool AapHighResolutionMicrophoneCapability::GetDeviceSetting(const std::string& settingName, bool defaultValue)
    {
        const auto value = device.LoadSettingBool(settingName);
        return value.has_value() ? value.value() : defaultValue;
    }

    bool AapHighResolutionMicrophoneCapability::GetGlobalSetting(
        const std::string& settingName,
        bool defaultValue)
    {
        const auto value = _settingsService->GetSetting(GlobalSettingsContainer, settingName);
        if (value.is_boolean())
            return value.as_boolean()->get();

        Logger::Error("Failed to read global boolean setting %s", settingName.c_str());
        return defaultValue;
    }

    void AapHighResolutionMicrophoneCapability::OnSettingUpdated(
        const UpdatedSettingNotification& notification)
    {
        if (notification.GetContainerName() != GlobalSettingsContainer)
            return;

        const auto settingName = notification.GetSettingName();
        if (settingName != AgcSetting &&
            settingName != KeepActiveSetting)
        {
            return;
        }

        const auto value = notification.GetValue();
        if (!value.is_boolean())
        {
            Logger::Error("Global microphone setting %s must be boolean",
                std::string{settingName}.c_str());
            return;
        }

        const bool enabled = value.as_boolean()->get();
        {
            std::lock_guard lock{_stateMutex};
            if (settingName == AgcSetting)
                _useAutomaticGainControl = enabled;
            else if (settingName == KeepActiveSetting)
                _keepMicrophoneActive = enabled;
        }

        if (settingName == KeepActiveSetting)
            _monitorCondition.notify_all();
    }

    AapHighResolutionMicrophoneCapability::AapHighResolutionMicrophoneCapability(AapDevice& device, std::shared_ptr<AapStemRouting> routing, std::shared_ptr<PairMicrophone> pair)
        : AapCapability("highResolutionMicrophone", false, device), _stemRouting(std::move(routing)),
          _pair(std::move(pair)), _owner(++_pair->generation)
    {
        _settingsService = device.GetSettingsService();
        _enabled = GetDeviceSetting(EnabledSetting, false);
        _useAutomaticGainControl = GetGlobalSetting(AgcSetting, true);
        if (_stemRouting) {
            const auto saved = device.LoadSettingString(GestureSetting);
            if (saved && GestureMask(*saved)) _muteGesture = *saved;
        }
        _keepMicrophoneActive = GetGlobalSetting(KeepActiveSetting, true);

        _settingsUpdateEventId = _settingsService->GetOnSettingUpdateEvent().Subscribe(
            [this](size_t, const UpdatedSettingNotification& notification)
            {
                OnSettingUpdated(notification);
            });

        _microphoneWatcherEventId = _microphoneWatcher.GetEvent().Subscribe(
            [this](size_t, const AapMicrophoneWatcher::AudioFrames& frames)
            {
                if (_pair->generation != _owner || !_microphoneStreamActive.load() || frames.empty())
                    return;

                _lastAudioPacketTime = GetSteadyMilliseconds();
                if (!_captureActive.load())
                    return;

                {
                    std::lock_guard lock{_audioQueueMutex};
                    if (_audioQueue.size() >= AudioQueueCapacity)
                        _audioQueue.pop_front();
                    _audioQueue.push_back({frames, _muted.load()});
                }
                _audioQueueCondition.notify_one();
            });

        _clientStateChangedEventId = device.GetClientStateChangedEvent().Subscribe(
            [this](size_t, ClientState state)
            {
                if (state == ClientState::Connected)
                {
                    const bool wasAvailable = isAvailable;
                    isAvailable = true;
                    StartMonitor();
                    if (!wasAvailable)
                        _onChanged.FireEvent(*this);
                }
                else if (state == ClientState::Reconnecting)
                {
                    Reset();
                    _onChanged.FireEvent(*this);
                }
            });
    }

    AapHighResolutionMicrophoneCapability::~AapHighResolutionMicrophoneCapability()
    {
        _settingsService->GetOnSettingUpdateEvent().Unsubscribe(_settingsUpdateEventId);
        StopMonitor();
        _microphoneWatcher.GetEvent().Unsubscribe(_microphoneWatcherEventId);
    }

    bool AapHighResolutionMicrophoneCapability::IsSupported(unsigned short model)
    {
        // Only AirPods with the H2 chip are supported; other AirPods and Beats are not supported.
        switch (static_cast<AapModelIds>(model))
        {
        case AapModelIds::airpods4:
        case AapModelIds::airpods4anc:
        case AapModelIds::airpods5wcc:
        case AapModelIds::airpods5:
        case AapModelIds::airpodsprousbc:
        case AapModelIds::airpodspro2:
        case AapModelIds::airpodspro3:
        case AapModelIds::airpodsmax2:
            return true;
        default:
            return false;
        }
    }

    nlohmann::json AapHighResolutionMicrophoneCapability::CreateJsonBody()
    {
        std::lock_guard lock{_stateMutex};
        auto bodyJson = nlohmann::json::object();
        bodyJson["selected"] = _enabled;
        if (_stemRouting) bodyJson["muteGesture"] = _muteGesture;
        const auto now = GetSteadyMilliseconds();
        const bool ready = _enabled && _sourceReady && now - _lastSourcePoll < StallTimeout.count();
        bodyJson["sourceReady"] = ready;
        if (ready) bodyJson["sourceName"] = _sourceName;
        bodyJson["muted"] = ready && _muted.load();
        bodyJson["framesArriving"] = _enabled && _microphoneStreamActive && _lastAudioPacketTime > 0 &&
            now - _lastAudioPacketTime < StallTimeout.count();
        bodyJson["decodedFramesArriving"] = _enabled && _captureActive && _lastDecodedTime > 0 &&
            now - _lastDecodedTime < StallTimeout.count();
        return bodyJson;
    }

    void AapHighResolutionMicrophoneCapability::OnReceivedData(const std::vector<unsigned char>& data)
    {
        if (_stemRouting) {
            if (const auto press = AapStemControlStateWatcher::ParsePress(data)) {
                std::lock_guard lock{_stateMutex};
                const bool matched = (_armedMask == 1 && press->Press == AapStemControlPress::SinglePress) ||
                                     (_armedMask == 2 && press->Press == AapStemControlPress::DoublePress);
                if (_pair->generation == _owner && _enabled && matched && _armedMask == GestureMask(_muteGesture)) {
                    // A late Pulse response must never replay old squeezes.
                    if (_pendingPresses.size() == 8) _pendingPresses.pop_front();
                    _pendingPresses.push_back(GetSteadyMilliseconds());
                    _monitorCondition.notify_one();
                }
                return;
            }
        }
        _microphoneWatcher.ProcessResponse(data);
    }

    void AapHighResolutionMicrophoneCapability::Reset()
    {
        // A disconnect can arrive on the Bluetooth reader. The monitor owns
        // mixer I/O and teardown, including when Pulse is slow to respond.
        {
            std::lock_guard lock{_stateMutex};
            ++_connectionEpoch;
            ++_gestureRevision;
            _pendingPresses.clear();
            _sourceReady = false;
            _lastAudioPacketTime = 0;
            _lastDecodedTime = 0;
        }
        _monitorCondition.notify_one();
        Capability::Reset();
    }

    void AapHighResolutionMicrophoneCapability::StartMonitor()
    {
        if (_pair->generation != _owner) return;
        std::lock_guard lifecycleLock{_monitorLifecycleMutex};
        if (!_monitorThread.joinable()) {
            _stopMonitor = false;
            _monitorThread = std::thread(&AapHighResolutionMicrophoneCapability::MonitorLoop, this);
        }
        _monitorCondition.notify_one();
    }

    void AapHighResolutionMicrophoneCapability::StopMonitor()
    {
        std::lock_guard lifecycleLock{_monitorLifecycleMutex};
        _stopMonitor = true;
        _monitorCondition.notify_all();
        if (_monitorThread.joinable()) _monitorThread.join();
    }

    bool AapHighResolutionMicrophoneCapability::IsStereo()
    {
        auto audio = device.GetAudioClient();
        const auto card = audio->GetCardInfoByName(audio->GetNameFromMac(device.GetAddress()));
        return card && (card->activeProfile.starts_with("a2dp-sink") || card->activeProfile.starts_with("a2dp_sink"));
    }

    // Only the monitor thread touches the source, routing overlay and chime.
    // Signal callbacks just queue fresh physical edges for the current binding.
    void AapHighResolutionMicrophoneCapability::ReleaseMuteControls()
    {
        if (_stemRouting) _stemRouting->SetMicrophone(device, 0);
        _chime.Stop();
        _pair->RestoreOriginalMute();
    }

    void AapHighResolutionMicrophoneCapability::UpdateMuteControls(bool stereo, bool recording)
    {
        const auto now = GetSteadyMilliseconds();
        const bool frames = _microphoneStreamActive && _lastAudioPacketTime > 0 &&
            now - _lastAudioPacketTime < StallTimeout.count();
        const bool decoded = _captureActive && _lastDecodedTime > 0 && now - _lastDecodedTime < StallTimeout.count();
        auto readSource = [&]() {
            return _pair->source && _pair->source->IsOpen() && stereo ?
                device.GetAudioClient()->GetOwnedSourceMute(_pair->source->GetSourceName(), _pair->source->GetSessionId()) :
                std::optional<SourceMuteState>{};
        };
        auto source = readSource();
        unsigned char mask;
        bool bindingChanged, release, priorMute;
        uint64_t revision;
        std::deque<int64_t> presses;
        {
            std::lock_guard lock{_stateMutex};
            revision = _gestureRevision;
            priorMute = _muted;
            const bool ready = source && _enabled && !_stopMonitor;
            mask = ready && (frames || (!_keepMicrophoneActive && !recording)) ? GestureMask(_muteGesture) : 0;
            release = !_enabled || _muteGesture == "off";
            bindingChanged = mask != _appliedMask;
            if (bindingChanged || _armedMask != mask) {
                _armedMask = 0;
                _pendingPresses.clear();
            } else {
                presses.swap(_pendingPresses);
            }
        }
        // Never wait for Pulse, the chime worker, or a transport write while
        // holding the lock used by WebSocket status and the Bluetooth reader.
        if (bindingChanged || (release && _pair->lastMuteWrite)) {
            if (release) ReleaseMuteControls();
            else _chime.Stop();
            if (_stemRouting) _stemRouting->SetMicrophone(device, mask);
            _appliedMask = mask;
            if (source) source = readSource();
        }
        {
            std::lock_guard lock{_stateMutex};
            if (_gestureRevision == revision) _armedMask = mask;
        }
        auto current = [&] {
            std::lock_guard lock{_stateMutex};
            return !_stopMonitor && _pair->generation == _owner && _enabled && _gestureRevision == revision && _armedMask == mask && mask;
        };
        for (const auto pressedAt : presses) {
            if (!current() || GetSteadyMilliseconds() - pressedAt > 1000) continue;
            source = readSource();
            if (!source || !current() || GetSteadyMilliseconds() - pressedAt > 1000) break;
            if (!_pair->lastMuteWrite || *_pair->lastMuteWrite != source->muted) _pair->originalMute = source->muted;
            const bool target = !source->muted;
            _pair->lastMuteWrite = target;
            if (!_pair->WriteMute(*source, target)) {
                source = readSource();
                break;
            }
            {
                std::lock_guard queueLock{_audioQueueMutex};
                _audioQueue.clear();
                _muted = target;
            }
            source->muted = target;
            if (!current()) break;
            if (GetSteadyMilliseconds() - pressedAt <= 1000)
                _chime.Play(device.GetAddress(), target);
        }
        bool changed;
        {
            std::lock_guard lock{_stateMutex};
            const bool ready = source && _enabled && !_stopMonitor && _gestureRevision == revision;
            const bool muted = ready && source->muted;
            changed = _sourceReady != ready || priorMute != muted || _framesArriving != frames ||
                _decodedFramesArriving != decoded;
            _sourceReady = ready;
            _lastSourcePoll = ready ? GetSteadyMilliseconds() : 0;
            _sourceName = ready ? _pair->source->GetSourceName() : "";
            if (ready) {
                _muted = muted;
                _pair->confirmedMute = muted;
            }
            _framesArriving = frames;
            _decodedFramesArriving = decoded;
        }
        if (changed) _onChanged.FireEvent(*this);
    }

    void AapHighResolutionMicrophoneCapability::DetachAudio()
    {
        if (_captureActive) StopCapture();
        if (_microphoneStreamActive) StopMicrophoneStream();
        if (_appliedMask && _stemRouting) _stemRouting->SetMicrophone(device, 0);
        _appliedMask = 0;
        _chime.Stop();
        bool changed;
        {
            std::lock_guard lock{_stateMutex};
            _armedMask = 0;
            _pendingPresses.clear();
            changed = _sourceReady || _framesArriving || _decodedFramesArriving;
            _sourceReady = _framesArriving = _decodedFramesArriving = false;
            _lastSourcePoll = 0;
            _sourceName.clear();
        }
        if (changed && !_stopMonitor && _pair->generation == _owner) _onChanged.FireEvent(*this);
    }

    bool AapHighResolutionMicrophoneCapability::RestorePublisherMute()
    {
        const auto source = device.GetAudioClient()->GetOwnedSourceMute(
            _pair->source->GetSourceName(), _pair->source->GetSessionId());
        if (!source) return false;
        if (_pair->confirmedMute && source->muted != *_pair->confirmedMute &&
            !_pair->WriteMute(*source, *_pair->confirmedMute)) return false;
        _muted = _pair->confirmedMute.value_or(source->muted);
        _pair->confirmedMute = _muted.load();
        _pair->restoreOnOpen = false;
        return true;
    }

    void AapHighResolutionMicrophoneCapability::MonitorLoop()
    {
        // A replacement device can be created before its predecessor's last
        // reference is dropped. Its worker waits until the old decoder joins.
        std::unique_lock transport{_pair->transport};
        if (_pair->generation != _owner || _stopMonitor) return;
        _muted = _pair->confirmedMute.value_or(false);
        auto epoch = _connectionEpoch.load();
        auto nextSourceAttempt = std::chrono::steady_clock::time_point{};
        auto nextStreamAttempt = std::chrono::steady_clock::time_point{};
        while (!_stopMonitor && _pair->generation == _owner) {
            const auto connection = _connectionEpoch.load();
            if (epoch != connection) {
                DetachAudio();
                epoch = connection;
            }
            bool enabled, keepAlive;
            {
                std::lock_guard lock{_stateMutex};
                enabled = _enabled;
                keepAlive = _keepMicrophoneActive;
            }
            const auto now = std::chrono::steady_clock::now();
            const bool stereo = enabled && device.GetClientState() == ClientState::Connected && IsStereo();
            if (!enabled) {
                DetachAudio();
                _pair->Close();
            } else if (!stereo) {
                DetachAudio();
            } else {
                if (_pair->source && !_pair->source->IsOpen()) {
                    DetachAudio();
                    _pair->source.reset();
                }
                if (!_pair->source && now >= nextSourceAttempt) {
                    auto source = std::make_shared<VirtualMicrophone>(device.GetAudioClient(),
                        AacEldDecoder::SampleRate, AacEldDecoder::Channels, device.GetAddress());
                    nextSourceAttempt = now + std::chrono::seconds(2);
                    if (source->IsOpen()) {
                        _pair->audio = device.GetAudioClient();
                        _pair->source = std::move(source);
                        _pair->restoreOnOpen = true;
                    }
                }
            }
            if (stereo && _pair->source && (!_pair->restoreOnOpen || RestorePublisherMute()) &&
                _pair->generation == _owner) {
                const auto application = _pair->source->GetConsumer();
                const bool recording = application.has_value();
                if (_captureActive && (!recording || _outputBroken)) StopCapture();
                if (recording && !_captureActive) StartCapture(application);
                const bool needStream = keepAlive || _captureActive;
                if (!needStream && _microphoneStreamActive) StopMicrophoneStream();
                if (needStream && !_microphoneStreamActive && now >= nextStreamAttempt) StartMicrophoneStream();
                if (_microphoneStreamActive && GetSteadyMilliseconds() -
                    std::max(_streamStartedTime, _lastAudioPacketTime.load()) >= StallTimeout.count()) {
                    StopMicrophoneStream();
                    nextStreamAttempt = now + std::chrono::seconds(2);
                }
                UpdateMuteControls(true, recording);
            }
            std::unique_lock lock{_monitorMutex};
            _monitorCondition.wait_for(lock, MonitorInterval);
        }
        DetachAudio();
        // A websocket Off also wins if the device vanished before this
        // worker's next iteration. A retired generation cannot close a newer pair.
        bool enabled;
        {
            std::lock_guard lock{_stateMutex};
            enabled = _enabled;
        }
        if (!enabled && _pair->generation == _owner) _pair->Close();
    }

    void AapHighResolutionMicrophoneCapability::StartMicrophoneStream()
    {
        if (_microphoneStreamActive.exchange(true))
            return;

        _streamStartedTime = GetSteadyMilliseconds();
        _lastAudioPacketTime = 0;
        SendData(AapSetMicrophoneOn{});
        Logger::Info("AirPods high-resolution microphone stream started");
    }

    void AapHighResolutionMicrophoneCapability::StopMicrophoneStream()
    {
        if (!_microphoneStreamActive.exchange(false))
            return;

        if (device.GetClientState() == ClientState::Connected)
            SendData(AapSetMicrophoneOff{});


        Logger::Info("AirPods high-resolution microphone stream stopped");
    }

    bool AapHighResolutionMicrophoneCapability::StartCapture(const std::optional<std::string>& application)
    {
        auto decoder = std::make_unique<AacEldDecoder>();
        if (!decoder->IsOpen())
            return false;

        bool useAutomaticGainControl;
        {
            std::lock_guard lock{_stateMutex};
            useAutomaticGainControl = _useAutomaticGainControl;
        }

        auto output = _pair->source->OpenOutput(useAutomaticGainControl);
        if (!output)
            return false;

        {
            std::lock_guard lock{_audioQueueMutex};
            _audioQueue.clear();
        }
        _outputBroken = false;
        _lastDecodedTime = 0;
        _captureActive = true;
        _decodeThread = std::thread(
            &AapHighResolutionMicrophoneCapability::DecodeLoop,
            this,
            std::move(decoder),
            std::move(output));

        UpdateCaptureState(true, application);
        return true;
    }

    void AapHighResolutionMicrophoneCapability::StopCapture()
    {
        if (!_captureActive.exchange(false))
            return;

        {
            std::lock_guard lock{_audioQueueMutex};
            _audioQueue.clear();
        }
        _audioQueueCondition.notify_all();
        if (_decodeThread.joinable())
            _decodeThread.join();

        UpdateCaptureState(false);
        Logger::Info("High-resolution microphone capture stopped");
    }

    void AapHighResolutionMicrophoneCapability::DecodeLoop(
        std::unique_ptr<AacEldDecoder> decoder,
        std::unique_ptr<VirtualMicrophoneOutput> output)
    {
        uint64_t decodedFrames = 0;
        uint64_t errors = 0;
        float levelEnvelope = 0.0f;
        std::vector<int16_t> pcm{};
        pcm.reserve(4096);

        while (_captureActive.load())
        {
            CapturedFrames batch{};
            {
                std::unique_lock lock{_audioQueueMutex};
                _audioQueueCondition.wait(lock, [this]()
                {
                    return !_captureActive.load() || !_audioQueue.empty();
                });

                if (!_captureActive.load())
                    break;

                batch = std::move(_audioQueue.front());
                _audioQueue.pop_front();
            }

            pcm.clear();
            for (const auto& accessUnit : batch.frames)
            {
                if (decoder->Decode(std::span<const unsigned char>{accessUnit}, pcm))
                {
                    ++decodedFrames;
                    _lastDecodedTime = GetSteadyMilliseconds();
                }
                else
                {
                    ++errors;
                    pcm.insert(pcm.end(), AacEldDecoder::FrameSamples * AacEldDecoder::Channels, 0);
                }
            }

            if (pcm.empty())
                continue;

            if (batch.muted || _muted) std::fill(pcm.begin(), pcm.end(), 0);
            const auto peak = output->Write(pcm);
            if (!peak.has_value())
            {
                _outputBroken = true;
                _monitorCondition.notify_all();
                break;
            }

            levelEnvelope = peak.value() >= levelEnvelope ? peak.value() : levelEnvelope * LevelRelease;
            _level = levelEnvelope;
            // NotifyLevelChanged(); // Enable when level is exposed in the capability JSON.

            if (decodedFrames > 0 && decodedFrames % 400 == 0)
            {
                const double seconds = static_cast<double>(decodedFrames * AacEldDecoder::FrameSamples) /
                                       AacEldDecoder::SampleRate;
                Logger::Info("High-resolution microphone: %llu frames (%.0fs), %llu errors, level %.2f",
                    static_cast<unsigned long long>(decodedFrames),
                    seconds,
                    static_cast<unsigned long long>(errors),
                    levelEnvelope);
            }
        }

        _level = 0.0f;
        Logger::Info("High-resolution microphone decoder stopped: %llu frames, %llu errors",
            static_cast<unsigned long long>(decodedFrames),
            static_cast<unsigned long long>(errors));
    }

    void AapHighResolutionMicrophoneCapability::UpdateCaptureState(
        bool active,
        const std::optional<std::string>& application)
    {
        // const bool changed = _active.exchange(active) != active; // Enable when active is exposed in JSON.
        _active.store(active);
        {
            std::lock_guard lock{_stateMutex};
            const std::string newApplication = active && application.has_value() ? application.value() : std::string{};
            // changed = changed || _application != newApplication; // Enable when application is exposed in JSON.
            _application = newApplication;
        }
        if (!active)
            _level = 0.0f;
        // if (changed)
        //     _onChanged.FireEvent(*this);
    }

    void AapHighResolutionMicrophoneCapability::NotifyLevelChanged()
    {
        const int64_t now = GetSteadyMilliseconds();
        int64_t previous = _lastLevelNotificationTime.load();
        if (now - previous < 100 || !_lastLevelNotificationTime.compare_exchange_strong(previous, now))
            return;
        _onChanged.FireEvent(*this);
    }

    void AapHighResolutionMicrophoneCapability::SetFromJson(const nlohmann::json& json)
    {
        if (_pair->generation != _owner || !json.contains(name) || !json.at(name).is_object())
            return;

        const auto& capability = json.at(name);
        const auto selection = capability.find("selected");
        const auto gesture = capability.find("muteGesture");
        if (selection != capability.end() && !selection->is_boolean()) return;
        if (gesture != capability.end() && (!_stemRouting || !gesture->is_string() ||
            (*gesture != "off" && *gesture != "single" && *gesture != "double"))) return;

        bool selectionChanged, gestureChanged, enabled;
        std::string mode;
        {
            std::lock_guard lock{_stateMutex};
            enabled = selection == capability.end() ? _enabled : selection->get<bool>();
            mode = gesture == capability.end() ? _muteGesture : gesture->get<std::string>();
            selectionChanged = _enabled != enabled;
            gestureChanged = _muteGesture != mode;
            if (!selectionChanged && !gestureChanged) return;
            _enabled = enabled;
            _muteGesture = mode;
            ++_gestureRevision;
            _pendingPresses.clear();
        }
        if (selectionChanged) device.SaveSettingBool(EnabledSetting, enabled);
        if (gestureChanged) device.SaveSettingString(GestureSetting, mode);
        StartMonitor();
        _monitorCondition.notify_one();
        _onChanged.FireEvent(*this);
    }
}
