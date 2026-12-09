// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#include "SettingsService.h"

#include <stdexcept>
#include <fstream>
#include <filesystem>

#include "Logger.h"

namespace MagicPodsCore {

namespace {
    constexpr auto MicAgc = "aap_mic_agc";
    constexpr auto MicKeepAlive = "aap_mic_keep_alive";

    void UpdateMicrophonePreference(MicrophonePreferences& preferences, std::string_view key,
                                    toml::node_view<toml::node> value) {
        if (key != MicAgc && key != MicKeepAlive) return;
        if (const auto enabled = value.as_boolean()) {
            auto& preference = key == MicAgc ? preferences.automaticGainControl : preferences.keepActive;
            preference = enabled->get();
        } else {
            Logger::Error("Global microphone setting %s must be boolean", std::string{key}.c_str());
        }
    }
}

SettingsService::SettingsService(const std::string& filePath) : _filePath(filePath), _onSettingUpdate{} {
    LoadFromFile();
    MergeDefaults(_settings, GetDefaults());
    WriteToFile();
    for (const auto key : {MicAgc, MicKeepAlive})
        UpdateMicrophonePreference(*_microphonePreferences, key, GetSetting("magicpods", key));
    // Each BlueZ device shares these values across replacement and teardown.
    // The listener belongs to the service and captures no device or capability.
    _onSettingUpdate.Subscribe([preferences = _microphonePreferences](size_t, const UpdatedSettingNotification& update) {
        if (update.GetContainerName() == "magicpods")
            UpdateMicrophonePreference(*preferences, update.GetSettingName(), update.GetValue());
    });
}

void SettingsService::LoadFromFile() {
    std::ifstream file(_filePath);
    if (!file.is_open()) {
        return;
    }

    try {
        _settings = toml::parse_file(_filePath);
    } catch (const toml::parse_error& e) {
        throw std::runtime_error("Failed to parse TOML file: " + std::string(e.what()));
    }
}

void SettingsService::WriteToFile() {
    std::filesystem::create_directories(std::filesystem::path(_filePath).parent_path());

    std::ofstream file(_filePath);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open file for writing: " + _filePath);
    }

    file << _settings;

    if (!file.good()) {
        throw std::runtime_error("Failed to write to file: " + _filePath);
    }
}

toml::table SettingsService::GetDefaults() {
    toml::table magicpods{};
    magicpods.insert_or_assign("animation", true);
    magicpods.insert_or_assign(MicAgc, true);
    magicpods.insert_or_assign(MicKeepAlive, true);
    magicpods.insert_or_assign("logLevel", static_cast<int>(LogLevel::Info));

    toml::table defaults{};
    defaults.insert_or_assign("magicpods", std::move(magicpods));
    return defaults;
}

const toml::table& SettingsService::GetSettingsAll() {
    return _settings;
}

toml::table SettingsService::GetSettingsAllWrapped() {
    toml::table wrapped;
    wrapped.insert_or_assign("settings", _settings);
    return wrapped;
}

const toml::table& SettingsService::GetSettings(const std::string& container) {
    auto containerTable = _settings[container].as_table();
    if (!containerTable) {
        _settings.insert_or_assign(container, toml::table{});
        containerTable = _settings[container].as_table();
    }
    return *containerTable;
}

toml::node_view<toml::node> SettingsService::GetSetting(const std::string& container, const std::string& name) {
    auto containerTable = _settings[container].as_table();
    if (!containerTable) {
        return toml::node_view<toml::node>{};
    }
    return (*containerTable)[name];
}

void SettingsService::SaveSettings(const toml::table& table) {
    auto settingsRoot = table["settings"].as_table();
    if (!settingsRoot) {
        throw std::invalid_argument("Table must contain 'settings' root key");
    }

    for (const auto& [containerName, containerData] : *settingsRoot) {
        if (auto incomingContainer = containerData.as_table()) {
            auto existingContainer = _settings[containerName].as_table();
            if (!existingContainer) {
                _settings.insert_or_assign(containerName, toml::table{});
                existingContainer = _settings[containerName].as_table();
            }

            for (const auto& [key, value] : *incomingContainer) {
                existingContainer->insert_or_assign(key, value);
            }
        }
    }

    WriteToFile();

    for (const auto& [containerName, containerData] : *settingsRoot) {
        if (auto incomingContainer = containerData.as_table()) {
            auto existingContainer = _settings[containerName].as_table();
            for (const auto& [key, value] : *incomingContainer) {
                auto savedValue = (*existingContainer)[key];
                _onSettingUpdate.FireEvent(UpdatedSettingNotification{containerName, key, savedValue});
            }
        }
    }
}

void SettingsService::SaveSetting(const std::string& container, const std::string& name, const toml::node& value) {
    auto containerTable = _settings[container].as_table();
    if (!containerTable) {
        _settings.insert_or_assign(container, toml::table{});
        containerTable = _settings[container].as_table();
    }
    containerTable->insert_or_assign(name, value);
    WriteToFile();

    auto savedValue = (*containerTable)[name];
    _onSettingUpdate.FireEvent(UpdatedSettingNotification{container, name, savedValue});
}

void SettingsService::SaveSetting(const std::string& container, const std::string& name, const toml::node_view<const toml::node>& value) {
    if (value) {
        auto containerTable = _settings[container].as_table();
        if (!containerTable) {
            _settings.insert_or_assign(container, toml::table{});
            containerTable = _settings[container].as_table();
        }
        containerTable->insert_or_assign(name, *value.node());
        WriteToFile();

        auto savedValue = (*containerTable)[name];
        _onSettingUpdate.FireEvent(UpdatedSettingNotification{container, name, savedValue});
    }
}

std::string SettingsService::GetConfigPath(const std::string &fileName) {
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"))
        return std::string(xdg) + "/magicpods/" + fileName;

    if (const char* home = std::getenv("HOME"))
        return std::string(home) + "/.config/magicpods/" + fileName;

    throw std::runtime_error("Cannot determine config path");    
}
}
