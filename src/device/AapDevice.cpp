// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#include "AapDevice.h"
#include "capabilities/aap/AapAncCapability.h"
#include "capabilities/aap/AapAncOffModeCapability.h"
#include "capabilities/aap/AapDigitalCrownCapability.h"
#include "capabilities/aap/AapConversationAwarenessCapability.h"
#include "capabilities/aap/AapConversationAwarenessStateCapability.h"
//#include "capabilities/aap/AapRawConversationAwarenessStateCapability.h"
#include "capabilities/aap/AapStemControlCapability.h"
#include "capabilities/aap/AapStemControlStateCapability.h"
#include "capabilities/aap/AapNoiseCancellationOneAirPodModeCapability.h"
#include "capabilities/aap/AapPressAndHoldAirPodModeCapability.h"
#include "capabilities/aap/AapPressAndHoldAirPodModeAncCapability.h"
#include "capabilities/aap/AapPressAndHoldDurationCapability.h"
#include "capabilities/aap/AapPressSpeedCapability.h"
#include "capabilities/aap/AapVolumeSwipeCapability.h"
#include "capabilities/aap/AapVolumeSwipeLengthCapability.h"
#include "capabilities/aap/AapPersonalizedVolumeCapability.h"
#include "capabilities/aap/AapToneVolumeCapability.h"
#include "capabilities/aap/AapMuteMicrophoneEndCallCapability.h"
#include "capabilities/aap/AapAdaptiveAudioNoiseCapability.h"
#include "capabilities/aap/AapBatteryCapability.h"
#include "capabilities/aap/AppAnimationCapability.h"
#include "capabilities/aap/AapEarDetectionCapability.h"
#include "capabilities/aap/AapEarDetectionStateCapability.h"
#include "capabilities/aap/AapHighResolutionMicrophoneCapability.h"
#include "capabilities/aap/AapCustomEqCapability.h"
#include "capabilities/aap/AapFwInfoCapability.h"
#include "capabilities/aap/AapHearingProtectionCapability.h"
#include "capabilities/aap/AapHearingProtectionStrengthCapability.h"
#include "capabilities/aap/AapOptimizedChargeCapability.h"
#include "capabilities/aap/AapSleepDetectionCapability.h"
#include "sdk/aap/setters/AapInit.h"
#include "sdk/aap/setters/AapInitExt.h"
#include "sdk/aap/setters/AapEnableNotifications.h"
#include "sdk/aap/setters/AapPrivateKeys.h"
#include "sdk/aap/setters/AapSetOwnsConnection.h"
#include "sdk/aap/enums/AapCmd.h"
#include "sdk/aap/enums/AapCmdSettings.h"
#include "capabilities/cmn/CmnBluetoothCodecCapability.h"
#include "Logger.h"

#include <algorithm>

namespace MagicPodsCore
{
    void AapDevice::OnResponseDataReceived(const std::vector<unsigned char> &data)
    {
        if (data.size() >= 8 &&
            data[4] == static_cast<unsigned char>(AapCmd::Settings) &&
            data[6] == static_cast<unsigned char>(AapCmdSettings::OwnsConnection))
        {
            Logger::Info("%s: AAP OwnsConnection status: %u", GetName().c_str(), static_cast<unsigned>(data[7]));
            if (data[7] == 0x00)
                _sinkWasRunning = false;
        }
        _onResponseDataRecived.FireEvent(data);
    }

    void AapDevice::ClaimConnectionOwnership(const char* reason)
    {
        if (!GetConnected() || !_client || !_client->IsStarted())
            return;

        Logger::Info("%s: Claiming AAP connection ownership (%s)", GetName().c_str(), reason);
        SendData(AapSetOwnsConnection{true});
    }

    AapDevice::AapDevice(std::shared_ptr<DBusDeviceInfo> deviceInfo,
        std::shared_ptr<PulseAudioClient> audioClient,
        std::shared_ptr<SettingsService> settingsService,
        std::shared_ptr<MediaController> mediaController,
        std::shared_ptr<DBusBasedBleAdvertisingService> bleService) : Device(deviceInfo, audioClient, settingsService, mediaController), _bleService{bleService}
    {
        _getOnAdReceivedEventId = _bleService->GetOnAdReceivedEvent().Subscribe([this](size_t id,  const MagicPodsCore::BleAdertisingData& adData){
            _onLeDataReceived.FireEvent(adData);
        });

        if (auto audioClient = GetAudioClient()) {
            const auto sinkPrefixes = audioClient->GetSinkPrefixesFromMac(GetAddress());
            const std::string cardName = audioClient->GetNameFromMac(GetAddress());

            _onAudioSinkStateChangedId = audioClient->GetAudioSinkStateChangedEvent().Subscribe([this, sinkPrefixes](size_t id, const SinkStateInfo& info) {
                const bool matchesDevice = std::any_of(sinkPrefixes.begin(), sinkPrefixes.end(), [&info](const std::string& prefix) {
                    return info.name.rfind(prefix, 0) == 0;
                });
                if (!matchesDevice)
                    return;

                if (info.running && !_sinkWasRunning) {
                    ClaimConnectionOwnership("audio sink running");
                }
                _sinkWasRunning = info.running;
            });

            _onAudioCardChangedId = audioClient->GatAudioCardPropertyChangedEvent().Subscribe([this, cardName](size_t id, const CardInfo& info) {
                if (info.name != cardName)
                    return;

                const bool becameActive = !info.activeProfile.empty() && info.activeProfile != "off" &&
                                          (_lastActiveProfile.empty() || _lastActiveProfile == "off");
                _lastActiveProfile = info.activeProfile;
                if (becameActive) {
                    ClaimConnectionOwnership("card profile activated");
                }
            });
        }

        _onConnectedChangedId = GetConnectedPropertyChangedEvent().Subscribe([this](size_t id, const bool connected) {
            if (!connected) {
                _sinkWasRunning = false;
                _lastActiveProfile.clear();
            }
        });
    }

    AapDevice::~AapDevice()
    {
        if (_bleService && _getOnAdReceivedEventId != 0)
            _bleService->GetOnAdReceivedEvent().Unsubscribe(_getOnAdReceivedEventId);
        if (auto audioClient = GetAudioClient()) {
            if (_onAudioSinkStateChangedId != 0)
                audioClient->GetAudioSinkStateChangedEvent().Unsubscribe(_onAudioSinkStateChangedId);
            if (_onAudioCardChangedId != 0)
                audioClient->GatAudioCardPropertyChangedEvent().Unsubscribe(_onAudioCardChangedId);
        }
        if (_onConnectedChangedId != 0)
            GetConnectedPropertyChangedEvent().Unsubscribe(_onConnectedChangedId);
    }

    void AapDevice::SendData(const AapRequest &setter) //TODO: MAKE COMMON CLASS FOR SETTERS
    {
        _client->SendData(setter.Request());
    }

    void AapDevice::FireAnimation(const nlohmann::json &json)
    {
        _onAnimationTriggered.FireEvent(json);
    }

    void AapDevice::StartVolumeReduction(AapVolumeReductionReason reason, int percent)
    {
        if (percent <= 0)
            return;
        if (percent > 100)
            percent = 100;

        bool& reasonActive = reason == AapVolumeReductionReason::EarDetection
            ? _earDetectionVolumeReductionActive
            : _conversationAwarenessVolumeReductionActive;

        if (reasonActive)
            return;

        reasonActive = true;
        if (_volumeReduced)
            return;

        auto audioClient = GetAudioClient();
        auto card = audioClient->GetCardInfoByName(audioClient->GetNameFromMac(GetAddress()));
        if (!card.has_value())
            return;

        auto defaultSinkName = audioClient->GetDefaultSinkName();
        if (!defaultSinkName.has_value())
            return;

        auto sink = audioClient->GetSinkInfoByName(defaultSinkName.value());
        if (!sink.has_value() || !sink->IsOnCard(card.value()))
            return;

        pa_cvolume targetVolume = sink->volume;
        for (uint8_t channel = 0; channel < targetVolume.channels; channel++)
        {
            targetVolume.values[channel] = static_cast<pa_volume_t>(
                static_cast<uint64_t>(targetVolume.values[channel]) * (100 - percent) / 100);
        }

        if (!audioClient->FadeSinkVolume(sink->index, sink->volume, targetVolume))
        {
            Logger::Warn("Failed to reduce headphones volume");
            return;
        }

        _savedVolume = sink->volume;
        _reducedVolume = targetVolume;
        _volumeSinkName = sink->name;
        _volumeReduced = true;
        Logger::Info("Headphones volume reduced by %d percent", percent);
    }

    void AapDevice::StopVolumeReduction(AapVolumeReductionReason reason)
    {
        bool& reasonActive = reason == AapVolumeReductionReason::EarDetection
            ? _earDetectionVolumeReductionActive
            : _conversationAwarenessVolumeReductionActive;

        if (!reasonActive)
            return;

        reasonActive = false;
        if (_earDetectionVolumeReductionActive || _conversationAwarenessVolumeReductionActive || !_volumeReduced)
            return;

        auto audioClient = GetAudioClient();
        auto sink = audioClient->GetSinkInfoByName(_volumeSinkName);
        if (sink.has_value() && pa_cvolume_equal(&sink->volume, &_reducedVolume))
        {
            if (!audioClient->FadeSinkVolume(sink->index, sink->volume, _savedVolume))
                Logger::Warn("Failed to restore headphones volume");
            else
                Logger::Info("Headphones volume restored");
        }

        _volumeReduced = false;
        _volumeSinkName.clear();
    }

    std::shared_ptr<AapDevice> AapDevice::Create(std::shared_ptr<DBusDeviceInfo> deviceInfo, std::shared_ptr<PulseAudioClient> audioClient, std::shared_ptr<SettingsService> settingsService, std::shared_ptr<MediaController> mediaController, std::shared_ptr<DBusBasedBleAdvertisingService> bleService)
    {
        // Shared from the start, so Init() can already hand a weak reference to the deferred client restart.
        auto device = std::make_shared<AapDevice>(deviceInfo, audioClient, settingsService, mediaController, bleService);

        device->capabilities.push_back(std::make_unique<CmnBluetoothCodecCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapBatteryCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapFwInfoCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapAncCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapConversationAwarenessCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapConversationAwarenessStateCapability>(*device));
        //device->capabilities.push_back(std::make_unique<AapRawConversationAwarenessStateCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapNoiseCancellationOneAirPodModeCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapPressAndHoldDurationCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapPressSpeedCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapVolumeSwipeCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapVolumeSwipeLengthCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapPersonalizedVolumeCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapToneVolumeCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapMuteMicrophoneEndCallCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapAdaptiveAudioNoiseCapability>(*device));
        device->capabilities.push_back(std::make_unique<AppAnimationCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapEarDetectionCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapEarDetectionStateCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapCustomEqCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapHearingProtectionCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapHearingProtectionStrengthCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapOptimizedChargeCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapSleepDetectionCapability>(*device));
        device->capabilities.push_back(std::make_unique<AapPressAndHoldAirPodModeCapability>(*device));

        //setting related
        if (AapStemControlCapability::IsSupported(deviceInfo->GetProductId()))
        {
            device->capabilities.push_back(std::make_unique<AapStemControlCapability>(*device));
            device->capabilities.push_back(std::make_unique<AapStemControlStateCapability>(*device));
        }

        if (AapPressAndHoldAirPodModeAncCapability::IsSupported(deviceInfo->GetProductId()))
            device->capabilities.push_back(std::make_unique<AapPressAndHoldAirPodModeAncCapability>(*device));

        if (AapHighResolutionMicrophoneCapability::IsSupported(deviceInfo->GetProductId()))
            device->capabilities.push_back(std::make_unique<AapHighResolutionMicrophoneCapability>(*device));
        
        if (AapAncOffModeCapability::IsSupported(deviceInfo->GetProductId()))
            device->capabilities.push_back(std::make_unique<AapAncOffModeCapability>(*device));

        if (AapDigitalCrownCapability::IsSupported(deviceInfo->GetProductId()))
            device->capabilities.push_back(std::make_unique<AapDigitalCrownCapability>(*device));

        device->_clientStartData.push_back(AapInit{}.Request());
        device->_clientStartData.push_back(AapEnableNotifications{AapNotificationsMode::Unknown2}.Request());
        device->_clientStartData.push_back(AapEnableNotifications{AapNotificationsMode::Unknown1}.Request());
        if (AapInitExt::IsSupported(deviceInfo->GetProductId()))
            device->_clientStartData.push_back(AapInitExt{}.Request());

        if (!device->LoadSettingString("irk").has_value() || !device->LoadSettingString("enc").has_value()) //TODO: irk and enc must be renamed to aap_irk and aap_enc
            device->_clientStartData.push_back(AapPrivateKeys{}.Request());

        //TODO: Add initData to client
        device->_client = Client::CreateL2CAP(deviceInfo->GetAddress(), 0x1001);

        device->Init();
        return device;
    }
}
