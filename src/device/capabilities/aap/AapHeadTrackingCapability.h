// MagicPodsCore Head Tracking Extension (GPL-3.0)
// Streams AirPods AAP 0x17 IMU orientation to $XDG_RUNTIME_DIR/magicpods-imu.sock

#pragma once

#include "AapCapability.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace MagicPodsCore
{
    class AapHeadTrackingCapability final : public AapCapability
    {
    private:
        std::atomic<bool> _enabled{false};
        int _imuSocket{-1};
        std::string _imuSocketPath{};

        void OpenImuSocket();
        void CloseImuSocket();
        void SendStartPackets();
        void SendStopPackets();
        void EmitImuDatagram(float yawDeg, float pitchDeg, float rollDeg,
                             float qw, float qx, float qy, float qz) const;

    protected:
        nlohmann::json CreateJsonBody() override;
        void OnReceivedData(const std::vector<unsigned char>& data) override;
        void Reset() override;

    public:
        explicit AapHeadTrackingCapability(AapDevice& device);
        ~AapHeadTrackingCapability() override;

        static bool IsSupported(unsigned short model);
        static bool IsSensorPacket(const unsigned char* data, size_t len);
        void SetFromJson(const nlohmann::json& json) override;
    };
}
