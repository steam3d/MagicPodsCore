// SPDX-License-Identifier: GPL-3.0
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>

namespace MagicPodsCore {
// Producers submit a weak identity only. The socket loop owns the snapshot,
// its temporary strong reference, and Close(), including pending deliveries.
template<class Device>
class DeviceStatusNotifications {
    using Task = std::function<void()>;
    using GetActive = std::function<std::shared_ptr<Device>()>;
    using Publish = std::function<void(Device&)>;
    std::mutex mutex;
    std::function<void(Task)> defer;
    GetActive active;
    Publish publish;
    std::shared_ptr<std::atomic_bool> open = std::make_shared<std::atomic_bool>(true);

public:
    DeviceStatusNotifications(std::function<void(Task)> defer, GetActive active, Publish publish)
        : defer(std::move(defer)), active(std::move(active)), publish(std::move(publish)) {}

    void Post(std::weak_ptr<Device> origin) {
        std::lock_guard lock{mutex};
        if (!open->load()) return;
        defer([origin = std::move(origin), open = open, active = active, publish = publish] {
            if (!open->load()) return;
            auto device = active();
            // A new BlueZ device may already own the same Bluetooth address.
            if (device && !origin.owner_before(device) && !device.owner_before(origin))
                publish(*device);
        });
    }

    void Close() {
        std::lock_guard lock{mutex}; // no producer may still be entering defer after Close returns
        open->store(false);
    }
};
}
