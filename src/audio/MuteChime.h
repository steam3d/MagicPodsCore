// SPDX-License-Identifier: GPL-3.0
#pragma once

#include <mutex>
#include <string>
#include <thread>

namespace MagicPodsCore {
    class MuteChime {
    public:
        // The caller has confirmed a fresh stem-triggered change to this microphone.
        void Play(const std::string& deviceAddress, bool muted);
        void Stop();

    private:
        std::mutex mutex;
        std::jthread player;
    };
}
