// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#pragma once

#include "AapCapability.h"

#include <mutex>
#include <string>

namespace MagicPodsCore
{
    class AapOwnsConnectionCapability : public AapCapability
    {
    private:
        size_t _clientStateChangedEventId{0};
        size_t _audioSinkStateChangedId{0};
        size_t _audioCardChangedId{0};
        mutable std::mutex _stateMutex{};
        bool _sinkWasRunning{false};
        std::string _lastActiveProfile{};

        static bool HasAppleDeviceId();
        void SaveSetting(bool b);
        bool LoadSetting();
        void ClaimConnectionOwnership(const char* reason);

    protected:
        nlohmann::json CreateJsonBody() override;
        void OnReceivedData(const std::vector<unsigned char>& data) override;
        void Reset() override;

    public:
        explicit AapOwnsConnectionCapability(AapDevice& device);
        ~AapOwnsConnectionCapability() override;
        static bool IsSupported(unsigned short model);
        void SetFromJson(const nlohmann::json& json) override;
    };
}
