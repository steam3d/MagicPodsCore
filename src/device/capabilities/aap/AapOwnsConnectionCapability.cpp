// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#include "AapOwnsConnectionCapability.h"
#include "Logger.h"
#include "sdk/aap/enums/AapCmd.h"
#include "sdk/aap/enums/AapCmdSettings.h"
#include "sdk/aap/enums/AapModelIds.h"
#include "sdk/aap/setters/AapSetOwnsConnection.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <fstream>
#include <string_view>

namespace MagicPodsCore
{
    namespace
    {
        constexpr auto BluetoothMainConfPath = "/etc/bluetooth/main.conf";
        constexpr auto AppleDeviceIdPrefix = "bluetooth:004c:";

        std::string Trim(std::string_view view)
        {
            size_t start = 0;
            while (start < view.size() && std::isspace(static_cast<unsigned char>(view[start])))
                ++start;

            size_t end = view.size();
            while (end > start && std::isspace(static_cast<unsigned char>(view[end - 1])))
                --end;

            return std::string{view.substr(start, end - start)};
        }

        std::string ToLower(std::string value)
        {
            std::transform(value.begin(), value.end(), value.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return value;
        }
    }

    bool AapOwnsConnectionCapability::HasAppleDeviceId()
    {
        errno = 0;
        std::ifstream file(BluetoothMainConfPath);
        if (!file.is_open())
        {
            if (errno == EACCES || errno == EPERM)
            {
                Logger::Debug("Cannot read %s without root privileges; omitting DeviceID check",
                    BluetoothMainConfPath);
                return true;
            }
            return false;
        }

        bool inGeneralSection = false;
        std::string line;
        while (std::getline(file, line))
        {
            const std::string trimmed = Trim(line);
            if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';')
                continue;

            if (trimmed.front() == '[' && trimmed.back() == ']')
            {
                inGeneralSection = (ToLower(Trim(std::string_view{trimmed}.substr(1, trimmed.size() - 2))) == "general");
                continue;
            }

            if (!inGeneralSection)
                continue;

            const size_t eqPos = trimmed.find('=');
            if (eqPos == std::string::npos)
                continue;

            const std::string key = ToLower(Trim(std::string_view{trimmed}.substr(0, eqPos)));
            if (key != "deviceid")
                continue;

            const std::string value = ToLower(Trim(std::string_view{trimmed}.substr(eqPos + 1)));
            if (value.rfind(AppleDeviceIdPrefix, 0) == 0)
                return true;
        }

        return false;
    }

    bool AapOwnsConnectionCapability::IsSupported(unsigned short model)
    {
        bool modelSupported = false;
        switch (static_cast<AapModelIds>(model))
        {
        case AapModelIds::airpods2:
        case AapModelIds::airpods3:
        case AapModelIds::airpods4:
        case AapModelIds::airpods4anc:
        case AapModelIds::airpods5wcc:
        case AapModelIds::airpods5:
        case AapModelIds::airpodspro:
        case AapModelIds::airpodspro2:
        case AapModelIds::airpodsprousbc:
        case AapModelIds::airpodspro3:
        case AapModelIds::airpodsmax:
        case AapModelIds::airpodsmax2024:
        case AapModelIds::airpodsmax2:
        case AapModelIds::powerbeatspro:
        case AapModelIds::powerbeatspro2:
        case AapModelIds::powerbeats4:
        case AapModelIds::powerbeatsfit:
        case AapModelIds::beatssolopro:
        case AapModelIds::beatsfitpro:
            modelSupported = true;
            break;
        default:
            modelSupported = false;
            break;
        }

        return modelSupported && HasAppleDeviceId();
    }

    void AapOwnsConnectionCapability::SaveSetting(bool b)
    {
        device.SaveSettingBool("own_connection", b);
    }

    bool AapOwnsConnectionCapability::LoadSetting()
    {
        std::optional<bool> setting = device.LoadSettingBool("own_connection");
        if (setting.has_value())
            return setting.value();

        return false; // default setting
    }

    void AapOwnsConnectionCapability::ClaimConnectionOwnership(const char* reason)
    {
        if (!LoadSetting())
            return;

        if (!device.GetConnected() || device.GetClientState() != ClientState::Connected)
            return;

        Logger::Info("%s: Claiming AAP connection ownership (%s)", device.GetName().c_str(), reason);
        SendData(AapSetOwnsConnection{true});
    }

    nlohmann::json AapOwnsConnectionCapability::CreateJsonBody()
    {
        auto bodyJson = nlohmann::json::object();
        bodyJson["selected"] = LoadSetting();
        return bodyJson;
    }

    void AapOwnsConnectionCapability::OnReceivedData(const std::vector<unsigned char>& data)
    {
        if (data.size() >= 8 &&
            data[4] == static_cast<unsigned char>(AapCmd::Settings) &&
            data[6] == static_cast<unsigned char>(AapCmdSettings::OwnsConnection))
        {
            Logger::Info("%s: AAP OwnsConnection status: %u",
                device.GetName().c_str(), static_cast<unsigned>(data[7]));
            if (data[7] == 0x00)
            {
                std::lock_guard lock{_stateMutex};
                _sinkWasRunning = false;
            }
        }
    }

    void AapOwnsConnectionCapability::Reset()
    {
        {
            std::lock_guard lock{_stateMutex};
            _sinkWasRunning = false;
            _lastActiveProfile.clear();
        }
        AapCapability::Reset();
    }

    AapOwnsConnectionCapability::AapOwnsConnectionCapability(AapDevice& device)
        : AapCapability("ownConnection", false, device)
    {
        _clientStateChangedEventId = device.GetClientStateChangedEvent().Subscribe(
            [this](size_t, ClientState state)
            {
                if (state == ClientState::Connected && !isAvailable)
                {
                    isAvailable = true;
                    _onChanged.FireEvent(*this);
                }
            });

        if (auto audioClient = device.GetAudioClient())
        {
            const auto sinkPrefixes = audioClient->GetSinkPrefixesFromMac(device.GetAddress());
            const std::string cardName = audioClient->GetNameFromMac(device.GetAddress());

            _audioSinkStateChangedId = audioClient->GetAudioSinkStateChangedEvent().Subscribe(
                [this, sinkPrefixes](size_t, const SinkStateInfo& info)
                {
                    const bool matchesDevice = std::any_of(sinkPrefixes.begin(), sinkPrefixes.end(),
                        [&info](const std::string& prefix)
                        {
                            return info.name.rfind(prefix, 0) == 0;
                        });
                    if (!matchesDevice)
                        return;

                    bool shouldClaim = false;
                    {
                        std::lock_guard lock{_stateMutex};
                        shouldClaim = info.running && !_sinkWasRunning;
                        _sinkWasRunning = info.running;
                    }

                    if (shouldClaim)
                        ClaimConnectionOwnership("audio sink running");
                });

            _audioCardChangedId = audioClient->GatAudioCardPropertyChangedEvent().Subscribe(
                [this, cardName](size_t, const CardInfo& info)
                {
                    if (info.name != cardName)
                        return;

                    bool becameActive = false;
                    {
                        std::lock_guard lock{_stateMutex};
                        becameActive = !info.activeProfile.empty() && info.activeProfile != "off" &&
                                       (_lastActiveProfile.empty() || _lastActiveProfile == "off");
                        _lastActiveProfile = info.activeProfile;
                    }

                    if (becameActive)
                        ClaimConnectionOwnership("card profile activated");
                });
        }
    }

    AapOwnsConnectionCapability::~AapOwnsConnectionCapability()
    {
        if (auto audioClient = device.GetAudioClient())
        {
            if (_audioSinkStateChangedId != 0)
                audioClient->GetAudioSinkStateChangedEvent().Unsubscribe(_audioSinkStateChangedId);
            if (_audioCardChangedId != 0)
                audioClient->GatAudioCardPropertyChangedEvent().Unsubscribe(_audioCardChangedId);
        }
        if (_clientStateChangedEventId != 0)
            device.GetClientStateChangedEvent().Unsubscribe(_clientStateChangedEventId);
    }

    void AapOwnsConnectionCapability::SetFromJson(const nlohmann::json& json)
    {
        if (!json.contains(name) || !json.at(name).is_object())
            return;

        const auto& capability = json.at(name);
        if (!capability.contains("selected") || !capability.at("selected").is_boolean())
        {
            Logger::Error("Error: %s::SetFromJson got no value or value is not a boolean", name.c_str());
            return;
        }

        const bool selected = capability.at("selected").get<bool>();
        const bool previous = LoadSetting();
        if (selected == previous)
            return;

        SaveSetting(selected);
        _onChanged.FireEvent(*this);

        if (selected)
        {
            bool sinkRunning = false;
            {
                std::lock_guard lock{_stateMutex};
                sinkRunning = _sinkWasRunning;
            }
            if (sinkRunning)
                ClaimConnectionOwnership("setting enabled");
        }
        else
        {
            std::lock_guard lock{_stateMutex};
            _sinkWasRunning = false;
        }

        Logger::Debug("AapOwnsConnectionCapability::SetFromJson set option to %s",
            selected ? "true" : "false");
    }
}
