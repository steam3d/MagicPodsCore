// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#pragma once

#include "Event.h"
#include "Device.h"
#include "sdk/aap/setters/AapRequest.h"
#include "ble_ads/DBusBasedBleAdvertisingService.h"
#include "settings/SettingsService.h"

namespace MagicPodsCore
{
    enum class AapVolumeReductionReason
    {
        EarDetection,
        ConversationAwareness,
    };

    class AapDevice : public Device
    {
    private:
        std::shared_ptr<DBusBasedBleAdvertisingService> _bleService{};
        size_t _getOnAdReceivedEventId = 0;
        size_t _onAudioSinkStateChangedId = 0;
        size_t _onAudioCardChangedId = 0;
        size_t _onConnectedChangedId = 0;
        bool _sinkWasRunning = false;
        std::string _lastActiveProfile{};
        Event<const std::vector<unsigned char>> _onResponseDataRecived{};
        Event<const BleAdertisingData> _onLeDataReceived{};        
        Event<const nlohmann::json> _onAnimationTriggered{};
        bool _earDetectionVolumeReductionActive{false};
        bool _conversationAwarenessVolumeReductionActive{false};
        bool _volumeReduced{false};
        std::string _volumeSinkName{};
        pa_cvolume _savedVolume{};
        pa_cvolume _reducedVolume{};
        void OnResponseDataReceived(const std::vector<unsigned char> &data) override;
        void ClaimConnectionOwnership(const char* reason);

    public:
        explicit AapDevice(std::shared_ptr<DBusDeviceInfo> deviceInfo, std::shared_ptr<PulseAudioClient> audioClient, std::shared_ptr<SettingsService> settingsService, std::shared_ptr<MediaController> mediaController, std::shared_ptr<DBusBasedBleAdvertisingService> bleService);
        ~AapDevice() override;
        Event<const std::vector<unsigned char>> &GetResponseDataRecived()
        {
            return _onResponseDataRecived;
        }

        Event<const BleAdertisingData> &GetLeDataReceived()
        {
            return _onLeDataReceived;
        }

        Event<const nlohmann::json> &GetAnimationTriggered()
        {
            return _onAnimationTriggered;
        }

        void SendData(const AapRequest &setter);
        void FireAnimation(const nlohmann::json &json);
        void StartVolumeReduction(AapVolumeReductionReason reason, int percent);
        void StopVolumeReduction(AapVolumeReductionReason reason);
        static std::shared_ptr<AapDevice> Create(std::shared_ptr<DBusDeviceInfo> deviceInfo, std::shared_ptr<PulseAudioClient> audioClient, std::shared_ptr<SettingsService> settingsService, std::shared_ptr<MediaController> mediaController, std::shared_ptr<DBusBasedBleAdvertisingService> bleService);
    };
}
