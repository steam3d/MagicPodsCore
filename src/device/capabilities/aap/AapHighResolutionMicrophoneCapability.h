// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// Based on the original implementation by Luan Ademi
// License: GPL-3.0

#pragma once

#include "AapCapability.h"
#include "AapStemControlCapability.h"
#include "audio/MuteChime.h"
#include "audio/VirtualMicrophone.h"
#include "sdk/aap/watchers/AapMicrophoneWatcher.h"
#include "settings/SettingsService.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace MagicPodsCore
{
    // Conversation Awareness is not turned off automatically to avoid confusing users.
    // TODO: Consider adding this option after receiving user feedback.
    class AapHighResolutionMicrophoneCapability : public AapCapability
    {
    private:
        static constexpr size_t AudioQueueCapacity = 256;
        static constexpr std::chrono::milliseconds MonitorInterval{400};
        static constexpr std::chrono::milliseconds StallTimeout{2000};
        static constexpr float LevelRelease = 0.85f;

        bool _enabled{false};
        bool _useAutomaticGainControl{true};
        std::shared_ptr<AapStemRouting> _stemRouting;
        MuteChime _chime;
        std::string _muteGesture{"off"};
        unsigned char _armedMask{};
        unsigned char _appliedMask{};  // Accessed only by the monitor.
        std::deque<int64_t> _pendingPresses;
        uint64_t _gestureRevision{};
        std::atomic<uint64_t> _connectionEpoch{};
        int64_t _lastSourcePoll{};
        bool _sourceReady{};
        std::string _sourceName;
        bool _framesArriving{};
        bool _decodedFramesArriving{};
        std::atomic<bool> _muted{false};
        std::optional<bool> _originalMute, _lastMuteWrite;
        std::atomic<int64_t> _lastDecodedTime{0};
        int64_t _streamStartedTime{};
        bool _keepMicrophoneActive{true};

        std::atomic<bool> _active{false};
        std::atomic<float> _level{0.0f};
        std::atomic<bool> _stopMonitor{false};
        std::atomic<bool> _microphoneStreamActive{false};
        std::atomic<bool> _captureActive{false};
        std::atomic<bool> _outputBroken{false};
        std::atomic<int64_t> _lastAudioPacketTime{0};
        std::atomic<int64_t> _lastLevelNotificationTime{0};

        std::string _application{};
        mutable std::mutex _stateMutex{};

        std::thread _monitorThread{};
        std::thread _decodeThread{};
        std::mutex _monitorLifecycleMutex{};
        std::mutex _monitorMutex{};
        std::condition_variable _monitorCondition{};

        struct CapturedFrames {
            AapMicrophoneWatcher::AudioFrames frames;
            bool muted;
        };
        std::deque<CapturedFrames> _audioQueue{};
        std::mutex _audioQueueMutex{};
        std::condition_variable _audioQueueCondition{};

        std::unique_ptr<VirtualMicrophone> _virtualMicrophone{};
        std::shared_ptr<SettingsService> _settingsService{};

        AapMicrophoneWatcher _microphoneWatcher{};
        size_t _microphoneWatcherEventId{};
        size_t _clientStateChangedEventId{};
        size_t _settingsUpdateEventId{};

        static int64_t GetSteadyMilliseconds();
        void StartMonitor();
        void StopMonitor();
        void MonitorLoop();
        void StartMicrophoneStream();
        void StopMicrophoneStream();
        bool StartCapture(const std::optional<std::string>& application);
        void StopCapture();
        void DecodeLoop(std::unique_ptr<class AacEldDecoder> decoder, std::unique_ptr<VirtualMicrophoneOutput> output);
        void UpdateMuteControls(bool stereo, bool recording);
        void ReleaseMuteControls();
        void StopAudio();
        bool IsStereo();
        bool WriteMute(const SourceMuteState& source, bool muted);
        void UpdateCaptureState(bool active, const std::optional<std::string>& application = std::nullopt);
        void NotifyLevelChanged();
        bool GetDeviceSetting(const std::string& settingName, bool defaultValue);
        bool GetGlobalSetting(const std::string& settingName, bool defaultValue);
        void OnSettingUpdated(const UpdatedSettingNotification& notification);

    protected:
        nlohmann::json CreateJsonBody() override;
        void OnReceivedData(const std::vector<unsigned char>& data) override;
        void Reset() override;

    public:
        AapHighResolutionMicrophoneCapability(AapDevice& device, std::shared_ptr<AapStemRouting> routing);
        ~AapHighResolutionMicrophoneCapability() override;
        static bool IsSupported(unsigned short model);
        void SetFromJson(const nlohmann::json& json) override;
    };
}
