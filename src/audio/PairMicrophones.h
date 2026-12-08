// SPDX-License-Identifier: GPL-3.0
#pragma once

#include "VirtualMicrophone.h"

#include <atomic>
#include <map>
#include <mutex>
#include <thread>

namespace MagicPodsCore
{
    // The graph source belongs to the enabled pair, not to a BlueZ object.
    // One transport monitor at a time may write its PCM, change mute, or
    // replace a publisher whose audio server has gone away.
    struct PairMicrophone
    {
        std::mutex transport;
        std::atomic<uint64_t> generation{};
        bool offlineReleasePending{};  // protected by the registry mutex
        std::shared_ptr<PulseAudioClient> audio;
        std::shared_ptr<VirtualMicrophone> source;
        std::optional<bool> originalMute, lastMuteWrite, confirmedMute;
        bool restoreOnOpen{};

        bool WriteMute(const SourceMuteState& sourceState, bool muted);
        void RestoreOriginalMute();
        void Close();
        ~PairMicrophone();

    };

    class PairMicrophones
    {
        std::mutex mutex;
        std::map<std::string, std::shared_ptr<PairMicrophone>> pairs;

    public:
        std::shared_ptr<PairMicrophone> Get(const std::string& address)
        {
            std::lock_guard lock{mutex};
            auto& pair = pairs[address];
            if (!pair) pair = std::make_shared<PairMicrophone>();
            pair->offlineReleasePending = false;
            return pair;
        }

        bool RemoveDisconnected(const std::string& address)
        {
            std::shared_ptr<PairMicrophone> pair;
            uint64_t generation;
            {
                std::lock_guard lock{mutex};
                auto it = pairs.find(address);
                if (it == pairs.end()) return false;
                pair = it->second;
                if (pair->offlineReleasePending) return true;
                pair->offlineReleasePending = true;
                generation = ++pair->generation;
            }
            // The retired transport may still be in a bounded Pulse operation.
            // Never suspend the socket server waiting to join that transport.
            // Keep the same slot for a reconnect racing this explicit Off.
            std::thread([pair = std::move(pair), generation] {
                std::lock_guard lock{pair->transport};
                if (pair->generation == generation) pair->Close();
            }).detach();
            return true;
        }
    };
}
