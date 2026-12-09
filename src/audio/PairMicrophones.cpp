// SPDX-License-Identifier: GPL-3.0
#include "PairMicrophones.h"
#include <system_error>
#include <thread>

namespace MagicPodsCore
{
    void GestureMute::Observe(bool muted)
    {
        if (change && change->last != muted)
            change.reset();
    }

    bool GestureMute::Toggle(bool muted, const std::function<bool(bool)>& write)
    {
        Observe(muted);
        if (!write(!muted))
            return false;
        change = Change{change ? change->original : muted, !muted};
        return true;
    }

    std::optional<bool> GestureMute::TakeRestoreTarget(std::optional<bool> current)
    {
        std::optional<bool> target;
        if (change && current == change->last && change->original != change->last)
            target = change->original;
        change.reset();
        return target;
    }

    uint64_t PairMicrophone::Attach(const std::function<bool()>& loadEnabled)
    {
        std::lock_guard lock{control};
        enabled = loadEnabled();
        const auto owner = ++generation;
        transportAvailable.notify_all();
        return owner;
    }

    bool PairMicrophone::SetEnabled(std::optional<uint64_t> owner, bool value, const std::function<void()>& save)
    {
        bool changed;
        {
            std::lock_guard lock{control};
            if (value && owner != generation.load()) return false;
            changed = enabled != value;
            if (!changed && owner) return false;
            // An addressed Off also applies to a replacement that attached
            // since the socket server looked up this device.
            save();
            enabled = value;
            if (value || transportInUse || !source) return changed;
            transportInUse = true;
        }
        // No transport is running to close this orphaned source. Release it
        // off the socket thread, reserving it until cleanup has finished.
        try {
            std::thread([pair = shared_from_this()]{ pair->EndTransport(); }).detach();
        } catch (const std::system_error&) {
            EndTransport();
        }
        return changed;
    }

    bool PairMicrophone::BeginTransport(uint64_t owner)
    {
        std::unique_lock lock{control};
        transportAvailable.wait(lock, [&]{ return !transportInUse || generation != owner; });
        if (generation != owner)
            return false;
        transportInUse = true;
        return true;
    }

    void PairMicrophone::EndTransport()
    {
        std::unique_lock lock{control};
        if (!enabled) {
            // Mixer cleanup can wait on Pulse. Keep the transport reserved while
            // allowing a reconnect or a new preference to be registered.
            lock.unlock();
            Close();
            lock.lock();
        }
        transportInUse = false;
        lock.unlock();
        transportAvailable.notify_all();
    }

    bool PairMicrophones::RemoveDisconnected(const std::string& address, const std::function<void()>& saveDisabled)
    {
        std::shared_ptr<PairMicrophone> pair;
        {
            std::lock_guard lock{mutex};
            const auto it = pairs.find(address);
            if (it == pairs.end()) return false;
            pair = it->second;
        }
        pair->SetEnabled(std::nullopt, false, saveDisabled);
        return true;
    }

    bool PairMicrophone::WriteMute(const SourceMuteState& sourceState, bool muted)
    {
        if (!source || !source->SetMute(sourceState.index, muted)) return false;
        for (int attempt = 0; attempt < 5; ++attempt) {
            const auto current = source->GetMute();
            if (!current || current->index != sourceState.index) return false;
            if (current->muted == muted) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }

    void PairMicrophone::RestoreOriginalMute()
    {
        if (!gestureMute.HasChange()) return;
        const auto current = source ? source->GetMute() : std::nullopt;
        const auto target = gestureMute.TakeRestoreTarget(current ? std::optional{current->muted} : std::nullopt);
        if (current && target)
            WriteMute(*current, *target);
    }

    void PairMicrophone::Close()
    {
        RestoreOriginalMute();
        source.reset();
        confirmedMute.reset();
        restoreOnOpen = false;
    }

    PairMicrophone::~PairMicrophone()
    {
        Close();
    }
}
