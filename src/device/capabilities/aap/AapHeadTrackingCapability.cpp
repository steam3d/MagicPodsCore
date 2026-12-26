// MagicPodsCore Head Tracking Extension (GPL-3.0)
// Streams AirPods AAP 0x17 IMU orientation to $XDG_RUNTIME_DIR/magicpods-imu.sock

#include "AapHeadTrackingCapability.h"

#include "Logger.h"
#include "sdk/aap/enums/AapModelIds.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace MagicPodsCore
{
    namespace
    {
        constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
        constexpr double kQuatScale = 32768.0;

        // Legacy AirPods Pro / AirPods 3 (service 14 @ 25 Hz)
        const std::vector<unsigned char> kStartLegacy{
            0x04, 0x00, 0x04, 0x00, 0x17, 0x00, 0x00, 0x00,
            0x10, 0x00, 0x10, 0x00, 0x08, 0xA1, 0x02, 0x42,
            0x0B, 0x08, 0x0E, 0x10, 0x02, 0x1A, 0x05, 0x01,
            0x40, 0x9C, 0x00, 0x00
        };
        const std::vector<unsigned char> kStopLegacy{
            0x04, 0x00, 0x04, 0x00, 0x17, 0x00, 0x00, 0x00,
            0x10, 0x00, 0x11, 0x00, 0x08, 0x7E, 0x10, 0x02,
            0x42, 0x0B, 0x08, 0x4E, 0x10, 0x02, 0x1A, 0x05,
            0x01, 0x00, 0x00, 0x00, 0x00
        };

        // RTBuddy DEVMOTION6 (newer AirPods Pro / 4 firmware, service 16 @ 50 Hz)
        const std::vector<unsigned char> kStartDevMotion6{
            0x04, 0x00, 0x04, 0x00, 0x17, 0x00, 0x00, 0x00,
            0x10, 0x00, 0x10, 0x00, 0x08, 0x93, 0x01, 0x42,
            0x0B, 0x08, 0x10, 0x10, 0x02, 0x1A, 0x05, 0x01,
            0x20, 0x4E, 0x00, 0x00
        };
        const std::vector<unsigned char> kStopDevMotion6{
            0x04, 0x00, 0x04, 0x00, 0x17, 0x00, 0x00, 0x00,
            0x10, 0x00, 0x10, 0x00, 0x08, 0x95, 0x01, 0x42,
            0x0B, 0x08, 0x10, 0x10, 0x02, 0x1A, 0x05, 0x01,
            0x00, 0x00, 0x00, 0x00
        };

        // AirPods Max 2 (service 6 @ 50 Hz)
        const std::vector<unsigned char> kStartMax2{
            0x04, 0x00, 0x04, 0x00, 0x17, 0x00, 0x00, 0x00,
            0x10, 0x00, 0x10, 0x00, 0x08, 0x98, 0x01, 0x42,
            0x0B, 0x08, 0x06, 0x10, 0x02, 0x1A, 0x05, 0x01,
            0x20, 0x4E, 0x00, 0x00
        };
        const std::vector<unsigned char> kStopMax2{
            0x04, 0x00, 0x04, 0x00, 0x17, 0x00, 0x00, 0x00,
            0x10, 0x00, 0x10, 0x00, 0x08, 0x9A, 0x01, 0x42,
            0x0B, 0x08, 0x06, 0x10, 0x02, 0x1A, 0x05, 0x01,
            0x00, 0x00, 0x00, 0x00
        };

        bool ReadVarint(const unsigned char* buf, size_t len, size_t& pos, uint64_t& out)
        {
            out = 0;
            unsigned shift = 0;
            while (pos < len && shift < 64)
            {
                const unsigned char b = buf[pos++];
                out |= static_cast<uint64_t>(b & 0x7F) << shift;
                if ((b & 0x80) == 0)
                    return true;
                shift += 7;
            }
            return false;
        }

        bool ExtractRtBuddyPayload(
            const unsigned char* packet,
            size_t len,
            int& serviceOut,
            const unsigned char*& payloadOut,
            size_t& payloadLenOut)
        {
            if (len < 12 ||
                packet[0] != 0x04 || packet[1] != 0x00 ||
                packet[2] != 0x04 || packet[3] != 0x00 ||
                packet[4] != 0x17 || packet[5] != 0x00)
            {
                return false;
            }

            const uint32_t descriptor =
                static_cast<uint32_t>(packet[6]) |
                (static_cast<uint32_t>(packet[7]) << 8) |
                (static_cast<uint32_t>(packet[8]) << 16) |
                (static_cast<uint32_t>(packet[9]) << 24);
            if (descriptor != 0x00100000u)
                return false;

            const uint16_t declaredLen =
                static_cast<uint16_t>(packet[10]) |
                (static_cast<uint16_t>(packet[11]) << 8);
            const size_t pbLen = std::min<size_t>(declaredLen, len - 12);
            const unsigned char* pb = packet + 12;

            size_t pos = 0;
            while (pos < pbLen)
            {
                uint64_t tag = 0;
                if (!ReadVarint(pb, pbLen, pos, tag))
                    return false;
                const uint32_t fieldNum = static_cast<uint32_t>(tag >> 3);
                const uint8_t wire = static_cast<uint8_t>(tag & 0x07);

                if (wire == 0)
                {
                    uint64_t ignored = 0;
                    if (!ReadVarint(pb, pbLen, pos, ignored))
                        return false;
                }
                else if (wire == 1)
                {
                    if (pos + 8 > pbLen) return false;
                    pos += 8;
                }
                else if (wire == 5)
                {
                    if (pos + 4 > pbLen) return false;
                    pos += 4;
                }
                else if (wire == 2)
                {
                    uint64_t subLen = 0;
                    if (!ReadVarint(pb, pbLen, pos, subLen) || pos + subLen > pbLen)
                        return false;
                    const unsigned char* sub = pb + pos;
                    pos += static_cast<size_t>(subLen);

                    if (fieldNum == 3 && subLen >= 60)
                    {
                        serviceOut = static_cast<int>(
                            static_cast<uint16_t>(sub[0]) | (static_cast<uint16_t>(sub[1]) << 8));
                        payloadOut = sub + 2;
                        payloadLenOut = static_cast<size_t>(subLen - 2);
                        return true;
                    }
                    if (fieldNum == 7)
                    {
                        int svc = -1;
                        const unsigned char* pl = nullptr;
                        size_t plLen = 0;
                        size_t cpos = 0;
                        while (cpos < subLen)
                        {
                            uint64_t ctag = 0;
                            if (!ReadVarint(sub, static_cast<size_t>(subLen), cpos, ctag))
                                break;
                            const uint32_t cnum = static_cast<uint32_t>(ctag >> 3);
                            const uint8_t cwire = static_cast<uint8_t>(ctag & 0x07);
                            if (cwire == 0)
                            {
                                uint64_t v = 0;
                                if (!ReadVarint(sub, static_cast<size_t>(subLen), cpos, v))
                                    break;
                                if (cnum == 1)
                                    svc = static_cast<int>(v);
                            }
                            else if (cwire == 2)
                            {
                                uint64_t l = 0;
                                if (!ReadVarint(sub, static_cast<size_t>(subLen), cpos, l) || cpos + l > subLen)
                                    break;
                                if (cnum == 3)
                                {
                                    pl = sub + cpos;
                                    plLen = static_cast<size_t>(l);
                                }
                                cpos += static_cast<size_t>(l);
                            }
                            else if (cwire == 1 && cpos + 8 <= subLen)
                            {
                                cpos += 8;
                            }
                            else if (cwire == 5 && cpos + 4 <= subLen)
                            {
                                cpos += 4;
                            }
                            else
                            {
                                break;
                            }
                        }
                        if (svc >= 0 && pl != nullptr && plLen > 0)
                        {
                            serviceOut = svc;
                            payloadOut = pl;
                            payloadLenOut = plLen;
                            return true;
                        }
                    }
                }
                else
                {
                    return false;
                }
            }
            return false;
        }

        int16_t ReadLeI16(const unsigned char* p)
        {
            return static_cast<int16_t>(
                static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
        }

        struct __attribute__((packed)) ImuDatagram
        {
            char magic[4];
            uint16_t version;
            uint16_t flags;
            float yawDeg;
            float pitchDeg;
            float rollDeg;
            float qw;
            float qx;
            float qy;
            float qz;
        };
    }

    AapHeadTrackingCapability::AapHeadTrackingCapability(AapDevice& device)
        : AapCapability("headTracking", false, device)
    {
        isAvailable = true;
        OpenImuSocket();
    }

    AapHeadTrackingCapability::~AapHeadTrackingCapability()
    {
        if (_enabled.load())
            SendStopPackets();
        CloseImuSocket();
    }

    bool AapHeadTrackingCapability::IsSupported(unsigned short model)
    {
        switch (static_cast<AapModelIds>(model))
        {
        case AapModelIds::airpods3:
        case AapModelIds::airpods4:
        case AapModelIds::airpods4anc:
        case AapModelIds::airpods5:
        case AapModelIds::airpods5wcc:
        case AapModelIds::airpodspro:
        case AapModelIds::airpodspro2:
        case AapModelIds::airpodspro3:
        case AapModelIds::airpodsprousbc:
        case AapModelIds::airpodsmax:
        case AapModelIds::airpodsmax2024:
        case AapModelIds::airpodsmax2:
        case AapModelIds::beatsfitpro:
        case AapModelIds::beatsstudiopro:
        case AapModelIds::beatssolo4:
        case AapModelIds::powerbeatspro2:
            return true;
        default:
            return false;
        }
    }

    bool AapHeadTrackingCapability::IsSensorPacket(const unsigned char* data, size_t len)
    {
        return len >= 12 &&
               data[0] == 0x04 && data[1] == 0x00 &&
               data[2] == 0x04 && data[3] == 0x00 &&
               data[4] == 0x17 && data[5] == 0x00;
    }

    void AapHeadTrackingCapability::OpenImuSocket()
    {
        if (const char* rt = std::getenv("XDG_RUNTIME_DIR"); rt && rt[0] != '\0')
            _imuSocketPath = std::string{rt} + "/magicpods-imu.sock";
        else
            _imuSocketPath = "/tmp/magicpods-imu.sock";

        _imuSocket = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    }

    void AapHeadTrackingCapability::CloseImuSocket()
    {
        if (_imuSocket >= 0)
        {
            close(_imuSocket);
            _imuSocket = -1;
        }
    }

    void AapHeadTrackingCapability::SendStartPackets()
    {
        device.SendRawData(kStartLegacy);
        device.SendRawData(kStartDevMotion6);
        device.SendRawData(kStartMax2);
    }

    void AapHeadTrackingCapability::SendStopPackets()
    {
        device.SendRawData(kStopLegacy);
        device.SendRawData(kStopDevMotion6);
        device.SendRawData(kStopMax2);
    }

    void AapHeadTrackingCapability::EmitImuDatagram(
        float yawDeg, float pitchDeg, float rollDeg,
        float qw, float qx, float qy, float qz) const
    {
        if (_imuSocket < 0 || _imuSocketPath.size() >= sizeof(sockaddr_un::sun_path))
            return;

        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, _imuSocketPath.c_str(), _imuSocketPath.size());

        ImuDatagram pkt{};
        std::memcpy(pkt.magic, "MPIM", 4);
        pkt.version = 1;
        pkt.flags = 0;
        pkt.yawDeg = yawDeg;
        pkt.pitchDeg = pitchDeg;
        pkt.rollDeg = rollDeg;
        pkt.qw = qw;
        pkt.qx = qx;
        pkt.qy = qy;
        pkt.qz = qz;

        (void)sendto(
            _imuSocket,
            &pkt,
            sizeof(pkt),
            MSG_DONTWAIT,
            reinterpret_cast<const sockaddr*>(&addr),
            sizeof(addr));
    }

    nlohmann::json AapHeadTrackingCapability::CreateJsonBody()
    {
        auto body = nlohmann::json::object();
        body["selected"] = _enabled.load();
        return body;
    }

    void AapHeadTrackingCapability::SetFromJson(const nlohmann::json& json)
    {
        if (!json.contains(name))
            return;

        const auto& cap = json.at(name);
        if (!cap.contains("selected") || !cap["selected"].is_boolean())
            return;

        const bool want = cap["selected"].get<bool>();
        const bool prev = _enabled.exchange(want);
        if (want == prev)
            return;

        if (want)
        {
            Logger::Info("Head tracking enabled via API");
            SendStartPackets();
        }
        else
        {
            Logger::Info("Head tracking disabled via API");
            SendStopPackets();
        }
        _onChanged.FireEvent(*this);
    }

    void AapHeadTrackingCapability::Reset()
    {
        if (_enabled.exchange(false))
            _onChanged.FireEvent(*this);
        isAvailable = true;
    }

    void AapHeadTrackingCapability::OnReceivedData(const std::vector<unsigned char>& data)
    {
        if (!_enabled.load())
            return;

        int service = -1;
        const unsigned char* payload = nullptr;
        size_t payloadLen = 0;
        if (!ExtractRtBuddyPayload(data.data(), data.size(), service, payload, payloadLen))
            return;

        if ((service != 6 && service != 14 && service != 16) ||
            payloadLen < 58 || payload[0] != 1 || payload[9] != 3)
        {
            return;
        }

        const double o1 = static_cast<double>(ReadLeI16(payload + 20));
        const double o2 = static_cast<double>(ReadLeI16(payload + 22));
        const double o3 = static_cast<double>(ReadLeI16(payload + 24));
        const double lenSq = (o1 * o1 + o2 * o2 + o3 * o3) / (kQuatScale * kQuatScale);
        if (lenSq < 0.01 || lenSq > 1.01)
            return;

        const double x = o1 / kQuatScale;
        const double y = o2 / kQuatScale;
        const double z = o3 / kQuatScale;
        const double w = std::sqrt(std::max(0.0, 1.0 - lenSq));
        const double norm = std::sqrt(x * x + y * y + z * z + w * w);
        const double qx = x / norm;
        const double qy = y / norm;
        const double qz = z / norm;
        const double qw = w / norm;

        const double r02 = 2.0 * (qx * qz + qy * qw);
        const double r22 = 1.0 - 2.0 * (qx * qx + qy * qy);
        const double r12 = 2.0 * (qy * qz - qx * qw);
        const double r10 = 2.0 * (qx * qy + qz * qw);
        const double r11 = 1.0 - 2.0 * (qx * qx + qz * qz);

        const float yawDeg = static_cast<float>(-std::atan2(r02, r22) * kRadToDeg);
        const float rollDeg = static_cast<float>(std::asin(std::clamp(-r12, -1.0, 1.0)) * kRadToDeg);
        const float pitchDeg = static_cast<float>(-std::atan2(r10, r11) * kRadToDeg);

        EmitImuDatagram(
            yawDeg, pitchDeg, rollDeg,
            static_cast<float>(qw),
            static_cast<float>(qx),
            static_cast<float>(qy),
            static_cast<float>(qz));
    }
}
