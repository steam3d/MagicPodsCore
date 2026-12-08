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
#include "capabilities/aap/ExternalHighResolutionMicrophoneCapability.h"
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
#include "capabilities/cmn/CmnBluetoothCodecCapability.h"

#include <cstdlib>
#include <string_view>

namespace MagicPodsCore
{
    void AapDevice::OnResponseDataReceived(const std::vector<unsigned char> &data)
    {
        _onResponseDataRecived.FireEvent(data);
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
    }

    AapDevice::~AapDevice()
    {
        if (_bleService && _getOnAdReceivedEventId != 0)
            _bleService->GetOnAdReceivedEvent().Unsubscribe(_getOnAdReceivedEventId);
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
        {
            const char* external = std::getenv("MAGICPODS_EXTERNAL_HD_MIC");
            if (external && std::string_view{external} == "1")
                device->capabilities.push_back(std::make_unique<ExternalHighResolutionMicrophoneCapability>());
            else
                device->capabilities.push_back(std::make_unique<AapHighResolutionMicrophoneCapability>(*device));
        }
        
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
