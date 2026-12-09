// SPDX-License-Identifier: GPL-3.0
#include "audio/PairMicrophones.h"
#include "settings/SettingsService.h"

#include <cstdlib>
#include <filesystem>
#include <future>
#include <iostream>
#include <stdexcept>

using namespace MagicPodsCore;

namespace
{
    void Check(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    struct SettingsFile
    {
        std::filesystem::path path;
        SettingsFile()
        {
            auto directory = (std::filesystem::temp_directory_path() / "magicpods-mic-test.XXXXXX").string();
            if (!mkdtemp(directory.data())) throw std::runtime_error("temporary settings directory");
            path = std::filesystem::path(directory) / "config.toml";
        }
        ~SettingsFile()
        {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
            std::filesystem::remove(path.parent_path(), ignored);
        }
    };

    std::weak_ptr<VirtualMicrophone> InstallPublisher(PairMicrophone& pair)
    {
        // An unconfigured publisher exercises retention and destruction without
        // connecting to the test machine's audio server.
        pair.source = std::make_shared<VirtualMicrophone>(nullptr, 64000, 1, "");
        return pair.source;
    }

    void TestOfflineOffDuringAttach()
    {
        PairMicrophones microphones;
        const std::string address = "00:00:00:00:00:01";
        const std::string container = "00_00_00_00_00_01";
        SettingsFile file;
        SettingsService settings(file.path.string());
        auto pair = microphones.Get(address);
        auto load = [&] { return settings.GetSetting(container, "aap_mic").value_or(false); };
        auto save = [&](bool value) { settings.SaveSetting(container, "aap_mic", value); };
        save(true);
        const auto previous = pair->Attach(load);
        Check(pair->BeginTransport(previous), "initial transport");
        auto publisher = InstallPublisher(*pair);
        auto previousPreferences = settings.GetMicrophonePreferences();
        settings.SaveSetting("magicpods", "aap_mic_agc", false);

        std::promise<void> notifying, attachStarted, finishNotification;
        auto listener = settings.GetOnSettingUpdateEvent().Subscribe([&](size_t, const UpdatedSettingNotification& update) {
            if (update.GetContainerName() == container && update.GetSettingName() == "aap_mic") {
                notifying.set_value();
                finishNotification.get_future().wait();
            }
        });
        auto off = std::async(std::launch::async, [&] {
            return microphones.RemoveDisconnected(address, [&] { save(false); });
        });
        notifying.get_future().wait();
        // Drop the departing capability's settings handle and acquire its
        // replacement while a real file-backed Off notification is in flight.
        auto currentPreferences = settings.GetMicrophonePreferences();
        const bool sharedPreferences = currentPreferences == previousPreferences;
        previousPreferences.reset();
        auto reconnect = std::async(std::launch::async, [&] {
            auto samePair = microphones.Get(address);
            attachStarted.set_value();
            return samePair->Attach(load);
        });
        attachStarted.get_future().wait();
        finishNotification.set_value();
        Check(off.get(), "addressed Off was rejected");
        const auto current = reconnect.get();
        settings.GetOnSettingUpdateEvent().Unsubscribe(listener);
        Check(!load() && !pair->IsEnabled(), "replacement used the old preference");
        Check(sharedPreferences && !currentPreferences->automaticGainControl && currentPreferences->keepActive,
              "replacement lost the current global microphone settings");
        settings.SaveSetting("magicpods", "aap_mic_keep_alive", false);
        Check(!currentPreferences->keepActive, "replacement missed a global settings update");
        pair->EndTransport();
        Check(publisher.expired(), "old transport left the disabled publisher alive");

        Check(pair->BeginTransport(current), "replacement transport");
        Check(pair->SetEnabled(current, true, [&] { save(true); }), "explicit re-enable failed");
        publisher = InstallPublisher(*pair);
        // The socket lookup preceded replacement, but its Off arrives after
        // the new owner has already read the saved preference.
        Check(pair->SetEnabled(previous, false, [&] { save(false); }), "Off on a replaced device was lost");
        Check(!pair->SetEnabled(previous, true, [&] { save(true); }), "retired transport re-enabled capture");
        pair->EndTransport();
        Check(!load() && !pair->IsEnabled() && publisher.expired(), "late Off left a live mic");
        SettingsService restarted(file.path.string());
        const auto restored = restarted.GetMicrophonePreferences();
        Check(!restored->automaticGainControl && !restored->keepActive &&
              restarted.GetSetting(container, "aap_mic").value_or(true) == false, "settings did not survive restart");
    }

    void TestOrphanRelease()
    {
        PairMicrophones microphones;
        const std::string address = "00:00:00:00:00:02";
        auto pair = microphones.Get(address);
        bool saved = true;
        const auto owner = pair->Attach([&] { return saved; });
        Check(pair->BeginTransport(owner), "initial transport");
        const auto publisher = InstallPublisher(*pair);
        pair->EndTransport();
        Check(!publisher.expired(), "disconnect removed an enabled publisher");
        Check(!microphones.RemoveDisconnected("unknown", [&] { saved = false; }), "unknown pair accepted");
        Check(saved, "an unknown address changed the setting");
        Check(microphones.RemoveDisconnected(address, [&] { saved = false; }), "offline Off rejected");
        Check(pair->BeginTransport(owner), "transport after orphan cleanup");
        Check(!saved && publisher.expired(), "offline Off kept an orphaned publisher");
        pair->EndTransport();
    }

    void TestMuteOwnership()
    {
        GestureMute gesture;
        bool mixer = false;
        int writes = 0;
        Check(!gesture.Toggle(mixer, [&](bool) { ++writes; return false; }), "denied write reported success");
        mixer = true;  // A user mutes through the mixer after the rejected gesture.
        if (auto restore = gesture.TakeRestoreTarget(mixer)) {
            ++writes;
            mixer = *restore;
        }
        Check(mixer && writes == 1, "releasing a rejected gesture undid the user's mute");

        auto accept = [&](bool value) { mixer = value; return true; };
        Check(gesture.Toggle(mixer, accept), "successful unmute was rejected");
        Check(gesture.TakeRestoreTarget(mixer) == true, "successful gesture lost its original mute");
        Check(gesture.Toggle(mixer, accept), "successful mute was rejected");
        mixer = false;
        gesture.Observe(mixer);
        mixer = true;
        Check(!gesture.TakeRestoreTarget(mixer), "release undid an observed external mixer change");
    }
}

int main()
{
    try {
        TestOfflineOffDuringAttach();
        TestOrphanRelease();
        TestMuteOwnership();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
