// SPDX-License-Identifier: GPL-3.0
#include "device/DeviceStatusNotifications.h"

#include <cstdlib>
#include <deque>
#include <future>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {
void Require(bool pass, const char* what) {
    if (!pass) { std::cerr << what << '\n'; std::exit(1); }
}

struct Device {
    const std::string address = "02:00:00:00:00:01";
    int revision{};
    std::thread monitor;
    std::promise<void> teardownStarted;
    ~Device() {
        if (monitor.joinable()) {
            Require(monitor.get_id() != std::this_thread::get_id(), "self-join on mic monitor");
            teardownStarted.set_value();
            monitor.join();
        }
    }
};
}

int main() {
    const auto socketThread = std::this_thread::get_id();
    auto active = std::make_shared<Device>();
    std::deque<std::function<void()>> queue;
    std::vector<int> published;
    MagicPodsCore::DeviceStatusNotifications<Device> notifications{
        [&](auto action) { queue.push_back(std::move(action)); },
        [&] {
            Require(std::this_thread::get_id() == socketThread, "producer acquired a strong device reference");
            return active;
        },
        [&](Device& device) { published.push_back(device.revision); }};

    // Pause a real monitor after scheduling, before its function returns. At
    // that exact point, BlueZ replaces the device at the same address and the
    // owner drops the final reference. Queued work must not retain that owner.
    std::promise<void> posted;
    auto postedFuture = posted.get_future();
    auto teardown = active->teardownStarted.get_future();
    std::weak_ptr<Device> old = active;
    active->monitor = std::thread([&, old] {
        notifications.Post(old);
        posted.set_value();
        teardown.wait();
    });
    postedFuture.wait();
    auto previous = std::move(active);
    active = std::make_shared<Device>();
    active->revision = 17;
    Require(old.use_count() == 1, "pending monitor notification retains the retired device");

    // Even a still-live retired device is not the active replacement.
    queue.front()();
    queue.pop_front();
    Require(published.empty(), "retired same-address device produced a replacement broadcast");
    previous.reset(); // destructor releases the blocked monitor, then joins it
    Require(old.expired(), "retired monitor was not synchronously joined");

    notifications.Post(old);
    notifications.Post(active);
    active->revision = 22; // normal delivery reads the current status on the owner loop
    while (!queue.empty()) { queue.front()(); queue.pop_front(); }
    Require(published == std::vector<int>{22}, "live status missing, stale, or duplicated");

    // A producer may outlive the socket loop (e.g. a deferred reconnect).
    // Stop posting before the app is destroyed, and discard queued deliveries.
    notifications.Post(active);
    notifications.Close();
    notifications.Post(active);
    Require(queue.size() == 1, "shutdown admitted a new post");
    queue.front()();
    Require(published.size() == 1, "late delivery touched the shut-down socket");
    return 0;
}
