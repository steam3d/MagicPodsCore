// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#pragma once

#include "AapCapability.h"

namespace MagicPodsCore
{
    // The user's normal button routing and the temporary HD mic binding share
    // one 0x39 register. Only the normal routing is stored as a native mask.
    class AapStemRouting
    {
        std::mutex mutex;
        unsigned char normal{};
        unsigned char microphone{};

    public:
        static constexpr auto MicrophoneGestureSetting = "aap_mic_mute_gesture";
        void SetNormal(AapDevice& device, unsigned char mask);
        void SetMicrophone(AapDevice& device, unsigned char mask);
    };

    class AapStemControlCapability : public AapCapability
    {
    private:
        std::shared_ptr<AapStemRouting> routing;
        unsigned char option{};
        size_t clientStateChangedEventId{};

    protected:
        nlohmann::json CreateJsonBody() override;
        void OnReceivedData(const std::vector<unsigned char> &data) override;

    public:
        explicit AapStemControlCapability(AapDevice& device, std::shared_ptr<AapStemRouting> routing);
        ~AapStemControlCapability() override;
        static bool IsSupported(unsigned short model);
        void SetFromJson(const nlohmann::json &json) override;
    };
}
