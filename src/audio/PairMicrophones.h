// SPDX-License-Identifier: GPL-3.0
#pragma once

#include "VirtualMicrophone.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace MagicPodsCore
{
    class GestureMute
    {
        struct Change { bool original, last; };
        std::optional<Change> change;

    public:
        void Observe(bool muted);
        bool Toggle(bool muted, const std::function<bool(bool)>& write);
        bool HasChange() const { return change.has_value(); }
        std::optional<bool> TakeRestoreTarget(std::optional<bool> current);
    };

    // The graph source belongs to the enabled pair, not to a BlueZ object.
    // One transport monitor at a time may write its PCM, change mute, or
    // replace a publisher whose audio server has gone away.
    struct PairMicrophone : std::enable_shared_from_this<PairMicrophone>
    {
    private:
        std::mutex control;
        std::condition_variable transportAvailable;
        bool transportInUse{};
        std::atomic<bool> enabled{};

    public:
        std::atomic<uint64_t> generation{};
        std::shared_ptr<VirtualMicrophone> source;
        GestureMute gestureMute;
        std::optional<bool> confirmedMute;
        bool restoreOnOpen{};

        uint64_t Attach(const std::function<bool()>& loadEnabled);
        bool IsEnabled() const { return enabled.load(); }
        bool SetEnabled(std::optional<uint64_t> owner, bool value, const std::function<void()>& save);
        bool BeginTransport(uint64_t owner);
        void EndTransport();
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
            return pair;
        }

        bool RemoveDisconnected(const std::string& address, const std::function<void()>& saveDisabled);
    };
}
