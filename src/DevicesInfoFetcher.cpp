// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#include "DevicesInfoFetcher.h"

#include "BtVendorIds.h"
#include "sdk/aap/AapHelper.h"
#include "sdk/sgb/GalaxyBudsHelper.h"
#include "sdk/pbp/PixelBudsHelper.h"
#include "StringUtils.h"
#include "Logger.h"
#include "device/GalaxyBudsDevice.h"
#include "device/PixelBudsDevice.h"
#include "device/AapDevice.h"
#include "device/BhfDevice.h"

#include <regex>
#include <iostream>
#include <algorithm>

namespace MagicPodsCore {

    void DevicesInfoFetcher::UpdateBleState()
    {
        toml::v3::node_view<toml::v3::node> settingValue = _settingsService->GetSetting("magicpods", "animation");

        if (settingValue.is_boolean()){
            bool value = settingValue.as_boolean()->get();
            // BLE scan keeps BlueZ discovery active and breaks auto-reconnect of other BLE devices,
            // so we start it only when there is a device that uses it
            if (value && HasAapDevice()){
                if (!_isBleScanStarted){
                    _bleService->StartListening();
                    _bleService->StartScan(true);
                    _isBleScanStarted = true;
                    Logger::Debug("Ble service started");
                }
            }
            else
            {
                if (_isBleScanStarted){
                    _bleService->StopScan();
                    _isBleScanStarted = false;
                    Logger::Debug("Ble service stopped");
                }
            }
        }
        else{
            Logger::Error("Failed to read animation setting");
        }
    }

    bool DevicesInfoFetcher::HasAapDevice() const
    {
        std::lock_guard lock{_devicesMutex};
        for (const auto& [address, device] : _devicesMap) {
            if (std::dynamic_pointer_cast<AapDevice>(device) != nullptr)
                return true;
        }
        return false;
    }

    DevicesInfoFetcher::DevicesInfoFetcher(const std::shared_ptr<SettingsService> &settingsService): _settingsService{settingsService} {
        _audioClient = std::make_shared<PulseAudioClient>();
        _mediaController = std::make_shared<MediaController>();
        _bleService = std::make_shared<DBusBasedBleAdvertisingService>(_dbusService);
        _onSettingsChangeId = _settingsService->GetOnSettingUpdateEvent().Subscribe([this](size_t id, const UpdatedSettingNotification& notification){
        if (notification.GetContainerName() == "magicpods" && notification.GetSettingName() == "animation")
                UpdateBleState();
        });

        FillDevicesMap();

        UpdateBleState();

        for (auto& device : _dbusService.GetAllDevices()) {
            Logger::Info("Device with address (known): %s", device->GetAddress().c_str());
        }

        _dbusService.GetOnDeviceAddedEvent().Subscribe([this](size_t listenerId, const std::shared_ptr<DBusDeviceInfo>& addedDeviceInfo) {
            Logger::Debug("OnDeviceAdded: %s", addedDeviceInfo->GetAddress().c_str());
            Logger::Info("Device with address (add): %s", addedDeviceInfo->GetAddress().c_str());
            if (!GetDevice(addedDeviceInfo->GetAddress())) {
                if (auto device = TryCreateDevice(addedDeviceInfo)) {
                    {
                        std::lock_guard lock{_devicesMutex};
                        if (!_devicesMap.emplace(addedDeviceInfo->GetAddress(), device).second) return;
                    }
                    _onDeviceAddEvent.FireEvent(device);
                    TrySelectNewActiveDevice();
                    UpdateBleState();
                }
            }
        });

        _dbusService.GetOnDeviceRemovedEvent().Subscribe([this](size_t listenerId, const std::shared_ptr<DBusDeviceInfo>& removedDeviceInfo) {
            Logger::Debug("OnDeviceRemoved: %s", removedDeviceInfo->GetAddress().c_str());
            if (auto device = GetDevice(removedDeviceInfo->GetAddress())) {
                _onDeviceRemoveEvent.FireEvent(device);
                {
                    std::lock_guard lock{_devicesMutex};
                    const auto it = _devicesMap.find(removedDeviceInfo->GetAddress());
                    if (it != _devicesMap.end() && it->second == device) _devicesMap.erase(it);
                }
                UpdateBleState();
            }

            TrySelectNewActiveDevice();
        });

        _dbusService.IsBluetoothAdapterPowered().GetEvent().Subscribe([this](size_t listenerId, bool newPoweredValue) {
            _onDefaultAdapterChangeEnabled.FireEvent(newPoweredValue);
        });
    }

DevicesInfoFetcher::~DevicesInfoFetcher()
{
    if (_isBleScanStarted)
        _bleService->StopScan();
    _settingsService->GetOnSettingUpdateEvent().Unsubscribe(_onSettingsChangeId);
}

    std::set<std::shared_ptr<Device>, DeviceComparator> DevicesInfoFetcher::GetDevices() const {
        std::set<std::shared_ptr<Device>, DeviceComparator> devices{};
        std::lock_guard lock{_devicesMutex};
        for (const auto& [key, value] : _devicesMap) {
            devices.emplace(value);
        }
        return devices;
    }

    std::shared_ptr<Device> DevicesInfoFetcher::GetDevice(const std::string& deviceAddress) const {
        std::lock_guard lock{_devicesMutex};
        const auto it = _devicesMap.find(deviceAddress);
        return it == _devicesMap.end() ? nullptr : it->second;
    }

    void DevicesInfoFetcher::Connect(const std::string& deviceAddress) {
        if (auto device = GetDevice(deviceAddress)) device->Connect();
    }

    void DevicesInfoFetcher::Disconnect(const std::string& deviceAddress) {
        if (auto device = GetDevice(deviceAddress)) device->Disconnect();
    }

    void DevicesInfoFetcher::SetCapabilities(const nlohmann::json &json)
    {
        Logger::Info("DevicesInfoFetcher::SetCapabilities");

        if (!json.contains("arguments") || !json["arguments"].contains("address") || !json["arguments"].contains("capabilities"))
        {
            Logger::Info("Error: missing required fields in SetCapabilities");
            return;
        }

        const auto& arguments = json.at("arguments");
        const auto& deviceAddress = arguments.at("address").get_ref<const std::string&>();
        const auto& capabilities = arguments.at("capabilities");

        if (auto device = GetDevice(deviceAddress)) {
            device->SetCapabilities(capabilities);
            return;
        }

        // Allow an address-specific Off after BlueZ removed the device.
        if (capabilities.is_object() && capabilities.contains("highResolutionMicrophone")) {
            const auto& mic = capabilities.at("highResolutionMicrophone");
            if (mic.is_object() && mic.contains("selected") && mic.at("selected") == false) {
                _microphones.RemoveDisconnected(deviceAddress, [&] {
                    auto container = deviceAddress;
                    std::replace(container.begin(), container.end(), ':', '_');
                    _settingsService->SaveSetting(container, "aap_mic", false);
                });
            }
        }
    }

    void DevicesInfoFetcher::EnableBluetoothAdapter() {
        _dbusService.EnableBluetoothAdapter();
    }

    void DevicesInfoFetcher::EnableBluetoothAdapterAsync(std::function<void(const sdbus::Error*)>&& callback) {
        _dbusService.EnableBluetoothAdapterAsync(std::move(callback));
    }

    void DevicesInfoFetcher::DisableBluetoothAdapter() {
        _dbusService.DisableBluetoothAdapter();
    }

    void DevicesInfoFetcher::DisableBluetoothAdapterAsync(std::function<void(const sdbus::Error*)>&& callback) {
        _dbusService.DisableBluetoothAdapterAsync(std::move(callback));
    }

    std::shared_ptr<Device> DevicesInfoFetcher::TryCreateDevice(const std::shared_ptr<DBusDeviceInfo>& deviceInfo) {

        Logger::Debug("%s (%s)", deviceInfo->GetName().c_str(), deviceInfo->GetAddress().c_str());
        Logger::Debug("    Vendor: %d",deviceInfo->GetVendorId());
        Logger::Debug("    Product: %d",deviceInfo->GetProductId());
        Logger::Debug("    Services:");
        for (const auto& uuid : deviceInfo->GetUuids()) {
            Logger::Debug("        %s", uuid.c_str());
        }

        if (AapHelper::IsAapDevice(deviceInfo->GetVendorId(), deviceInfo->GetProductId())){
            auto newDevice = AapDevice::Create(deviceInfo, _audioClient, _settingsService, _mediaController, _bleService, _microphones);
            newDevice->GetConnectedPropertyChangedEvent().Subscribe([this](size_t listenerId, bool newValue) {
                TrySelectNewActiveDevice();
            });
            return newDevice;
        }

        else if (std::pair<GalaxyBudsModelIds, std::string> keyPair{};
                 GalaxyBudsHelper::IsGalaxyBudsDevice(deviceInfo->GetUuids()) &&
                 ((keyPair = GalaxyBudsHelper::SearchModelColor(deviceInfo->GetUuids(), deviceInfo->GetName())).first != GalaxyBudsModelIds::Unknown))
        {
            auto newDevice = GalaxyBudsDevice::Create(deviceInfo, _audioClient, _settingsService, _mediaController, static_cast<unsigned short>(keyPair.first));
            newDevice->GetConnectedPropertyChangedEvent().Subscribe([this](size_t listenerId, bool newValue) {
                TrySelectNewActiveDevice();
            });
            return newDevice;
        }
        else if (PixelBudsModelIds model = PixelBudsHelper::SearchModel(deviceInfo->GetUuids(), deviceInfo->GetVendorId(), deviceInfo->GetProductId());
                 model != PixelBudsModelIds::Unknown)
        {
            auto newDevice = PixelBudsDevice::Create(deviceInfo, _audioClient, _settingsService, _mediaController, static_cast<unsigned short>(model));
            newDevice->GetConnectedPropertyChangedEvent().Subscribe([this](size_t listenerId, bool newValue) {
                TrySelectNewActiveDevice();
            });
            return newDevice;
        }
        //search headphones with handsfree service
        else if (auto uuids = deviceInfo->GetUuids();
                std::find(uuids.begin(), uuids.end(), "0000111e-0000-1000-8000-00805f9b34fb") != uuids.end()) {

                auto newDevice = BhfDevice::Create(deviceInfo, _audioClient, _settingsService, _mediaController);
                newDevice->GetConnectedPropertyChangedEvent().Subscribe([this](size_t listenerId, bool newValue) {
                TrySelectNewActiveDevice();
            });
            return newDevice;
        }
        return nullptr;
    }

    void DevicesInfoFetcher::FillDevicesMap() {
        // Called once during construction, before the BlueZ add/remove subscriptions.
        for (const auto& deviceInfo : _dbusService.GetPairedDevices()) {
            if (auto device = TryCreateDevice(deviceInfo)) {
                {
                    std::lock_guard lock{_devicesMutex};
                    _devicesMap.emplace(deviceInfo->GetAddress(), device);
                }
                _onDeviceAddEvent.FireEvent(device);
            }
        }

        TrySelectNewActiveDevice();

        std::lock_guard lock{_devicesMutex};
        Logger::Info("Devices created: %zu", _devicesMap.size());
    }

    void DevicesInfoFetcher::TrySelectNewActiveDevice() {
        std::shared_ptr<Device> previous, next;
        {
            std::lock_guard lock{_devicesMutex};
            previous = _activeDevice;
            if (previous && previous->GetConnected()) {
                const auto it = _devicesMap.find(previous->GetAddress());
                if (it != _devicesMap.end() && it->second == previous) return;
            }
            for (const auto& [address, device] : _devicesMap)
                if (device->GetConnected()) next = device;
            _activeDevice = next;
        }
        if (previous != next) _onActiveDeviceChangedEvent.FireEvent(next);
    }
}
