// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#include "PulseAudioClient.h"
#include "Logger.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <pulse/proplist.h>
#include <thread>

#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>

namespace
{
    bool IsSpeaker(const MagicPodsCore::SinkInfo& sink)
    {
        if (sink.activePortType == PA_DEVICE_PORT_TYPE_SPEAKER)
            return true;
        if (sink.activePortType != PA_DEVICE_PORT_TYPE_UNKNOWN)
            return false;

        std::string name = sink.activePort + " " + sink.name;
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char value) {
            return static_cast<char>(std::tolower(value));
        });
        return name.find("speaker") != std::string::npos;
    }

    struct TemporaryPulseConnection
    {
        pa_mainloop* MainLoop{};
        pa_context* Context{};

        ~TemporaryPulseConnection()
        {
            if (Context)
            {
                pa_context_disconnect(Context);
                pa_context_unref(Context);
            }
            if (MainLoop)
                pa_mainloop_free(MainLoop);
        }

        bool Connect(const char* name)
        {
            MainLoop = pa_mainloop_new();
            if (!MainLoop)
                return false;

            Context = pa_context_new(pa_mainloop_get_api(MainLoop), name);
            if (!Context || pa_context_connect(Context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0)
                return false;

            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (std::chrono::steady_clock::now() < deadline)
            {
                if (pa_mainloop_iterate(MainLoop, 0, nullptr) < 0)
                    return false;

                const auto state = pa_context_get_state(Context);
                if (state == PA_CONTEXT_READY)
                    return true;
                if (state == PA_CONTEXT_FAILED || state == PA_CONTEXT_TERMINATED)
                    return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return false;
        }

        bool Wait(pa_operation* operation)
        {
            if (!operation)
                return false;

            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (pa_operation_get_state(operation) == PA_OPERATION_RUNNING &&
                   std::chrono::steady_clock::now() < deadline)
            {
                if (pa_mainloop_iterate(MainLoop, 0, nullptr) < 0)
                {
                    pa_operation_cancel(operation);
                    pa_operation_unref(operation);
                    return false;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }

            const bool completed = pa_operation_get_state(operation) == PA_OPERATION_DONE;
            if (!completed) pa_operation_cancel(operation);
            pa_operation_unref(operation);
            return completed;
        }
    };
    struct SourceIdentity {
        uint32_t index, owner;
        bool muted;
        std::string session, fifo;
    };

    std::optional<SourceIdentity> ReadSource(TemporaryPulseConnection& connection, const std::string& name)
    {
        std::optional<SourceIdentity> result;
        auto operation = pa_context_get_source_info_by_name(connection.Context, name.c_str(),
            [](pa_context*, const pa_source_info* info, int eol, void* userdata) {
                if (eol || !info) return;
                const char* session = pa_proplist_gets(info->proplist, "deck.mic.session");
                const char* fifo = pa_proplist_gets(info->proplist, PA_PROP_DEVICE_STRING);
                *static_cast<std::optional<SourceIdentity>*>(userdata) = SourceIdentity{
                    info->index, info->owner_module, info->mute != 0, session ? session : "", fifo ? fifo : ""};
            }, &result);
        return connection.Wait(operation) ? result : std::nullopt;
    }

    std::optional<uint32_t> ServerCookie(TemporaryPulseConnection& connection)
    {
        std::optional<uint32_t> cookie;
        auto op = pa_context_get_server_info(connection.Context, [](pa_context*, const pa_server_info* info, void* user) {
            if (info) *static_cast<std::optional<uint32_t>*>(user) = info->cookie;
        }, &cookie);
        return connection.Wait(op) ? cookie : std::nullopt;
    }

    std::optional<SourceIdentity> ReadOwnedSource(TemporaryPulseConnection& connection,
        const std::string& name, const std::string& session, const MagicPodsCore::NativePipeSource* native)
    {
        if (native && ServerCookie(connection) != native->serverCookie) return std::nullopt;
        const auto source = ReadSource(connection, name);
        if (!source || source->session != session) return std::nullopt;
        if (native && (source->owner != native->module || source->fifo != native->fifo)) return std::nullopt;
        return source;
    }

    bool IsPipeModule(TemporaryPulseConnection& connection, uint32_t index)
    {
        bool pipe = false;
        auto op = pa_context_get_module_info(connection.Context, index, [](pa_context*, const pa_module_info* info, int eol, void* user) {
            if (!eol && info && info->name) *static_cast<bool*>(user) = std::string_view(info->name) == "module-pipe-source";
        }, &pipe);
        return connection.Wait(op) && pipe;
    }

    bool Unload(TemporaryPulseConnection& connection, uint32_t index)
    {
        bool success = false;
        auto op = pa_context_unload_module(connection.Context, index,
            [](pa_context*, int result, void* user) { *static_cast<bool*>(user) = result != 0; }, &success);
        return connection.Wait(op) && success;
    }

    bool SameFifo(const struct stat& a, const struct stat& b)
    {
        return S_ISFIFO(a.st_mode) && a.st_uid == geteuid() && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
    }

    std::string Receipt(const MagicPodsCore::NativePipeSource& owner)
    {
        return owner.fifo + "." + std::to_string(owner.serverCookie) + "." + std::to_string(owner.module) + ".owner";
    }

    bool DetachFifo(const MagicPodsCore::NativePipeSource& owner, struct stat& receipt)
    {
        if (lstat(Receipt(owner).c_str(), &receipt) < 0 || !S_ISFIFO(receipt.st_mode) || receipt.st_uid != geteuid())
            return false;
        struct stat named{};
        if (lstat(owner.fifo.c_str(), &named) < 0) return errno == ENOENT;
        return SameFifo(named, receipt) && unlink(owner.fifo.c_str()) == 0;
    }

    bool ReleasePipe(TemporaryPulseConnection& connection, const MagicPodsCore::NativePipeSource& owner)
    {
        struct stat before{}, after{};
        if (!DetachFifo(owner, before) || !Unload(connection, owner.module)) return false;
        const auto guard = Receipt(owner);
        if (lstat(guard.c_str(), &after) == 0 && SameFifo(before, after)) unlink(guard.c_str());
        return true;
    }

    bool IsSessionToken(const std::string& token)
    {
        if (token.size() != 36) return false;
        for (size_t n = 0; n < token.size(); ++n) {
            if (n == 8 || n == 13 || n == 18 || n == 23) {
                if (token[n] != '-') return false;
            } else if (!std::isxdigit(static_cast<unsigned char>(token[n]))) return false;
        }
        return true;
    }

}

namespace MagicPodsCore
{

    PulseAudioClient::PulseAudioClient()
    {
        ml = pa_mainloop_new();
        ctx = pa_context_new(pa_mainloop_get_api(ml), "MagicPodsCore");
        pa_context_connect(ctx, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr);
        if (!WaitReady())
        {
            Free();
            return;
        }
        ready.store(true);

        pa_context_set_subscribe_callback(ctx, [](pa_context *c, pa_subscription_event_type_t t, uint32_t idx, void *userdata) {
            auto* self = static_cast<PulseAudioClient*>(userdata);
            auto facility = t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
            auto type     = t & PA_SUBSCRIPTION_EVENT_TYPE_MASK;
            if (facility == PA_SUBSCRIPTION_EVENT_CARD) {

                pa_context_get_card_info_by_index(
                c,
                idx,
                [](pa_context*, const pa_card_info* info, int eol, void* userdata)
                {
                    auto* self = static_cast<PulseAudioClient*>(userdata);
                    CardInfo out;
                    if (eol || !info) return;

                    out.index = info->index;
                    if (info->name) out.name = info->name;
                    if (info->active_profile && info->active_profile->name) {
                        out.activeProfile = info->active_profile->name;
                    }

                    for (uint32_t i = 0; i < info->n_profiles; ++i) {
                        const auto& p = info->profiles[i];
                        if (p.name) {
                            out.profiles.emplace_back(
                                p.name,
                                p.description ? p.description : ""
                            );
                        }
                    }
                
                    self->_onAudioCardPropertyChangedEvent.FireEvent(out);            
                },
                self);

            }
        }, this);
        pa_context_subscribe(ctx, static_cast<pa_subscription_mask_t>(PA_SUBSCRIPTION_MASK_CARD), nullptr, nullptr);

        th = std::thread(&PulseAudioClient::MainLoop, this);
    }

    PulseAudioClient::~PulseAudioClient()
    {
        StopLoop();
    }

    bool PulseAudioClient::SetCardProfile(const std::string &name, const std::string &profile)
    {
        if (!ready.load() || !ctx || !ml) return false;

        bool ok = false;
        pa_operation* op = pa_context_set_card_profile_by_name(
            ctx,
            name.c_str(),
            profile.c_str(),
            [](pa_context*, int success, void* userdata) {
                *static_cast<bool*>(userdata) = success;
            },
            &ok
        );

        if (!op) return false;
        while (pa_operation_get_state(op) == PA_OPERATION_RUNNING)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));

        pa_operation_unref(op);

        return ok;
    }

    std::optional<CardInfo> PulseAudioClient::GetCardInfoByName(const std::string &name)
    {
        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-CardInfo"))
            return std::nullopt;

        std::pair<bool, CardInfo> card {false, {}};
            auto operation = pa_context_get_card_info_by_name(
                connection.Context,
                name.c_str(),
                [](pa_context*, const pa_card_info* info, int eol, void* userdata)
                {
                    auto* out = static_cast<std::pair<bool, CardInfo>*>(userdata);
                    if (eol || !info) return;

                    out->second.index = info->index;
                    if (info->name) out->second.name = info->name;
                    if (info->active_profile && info->active_profile->name) {
                        out->second.activeProfile = info->active_profile->name;
                    }

                    for (uint32_t i = 0; i < info->n_profiles; ++i) {
                        const auto& p = info->profiles[i];
                        if (p.name) {
                            out->second.profiles.emplace_back(
                                p.name,
                                p.description ? p.description : ""
                            );
                        }
                    }

                    out->first = true;
                },
                &card
            );

            if (!connection.Wait(operation))
                return std::nullopt;

            return card.first ? std::optional<CardInfo>(card.second) : std::nullopt;
    }

    std::optional<CardInfo> PulseAudioClient::GetCardInfoByIndex(uint32_t index)
    {
        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-CardInfo"))
            return std::nullopt;

        std::pair<bool, CardInfo> card {false, {}};
            auto operation = pa_context_get_card_info_by_index(
                connection.Context,
                index,
                [](pa_context*, const pa_card_info* info, int eol, void* userdata)
                {
                    auto* out = static_cast<std::pair<bool, CardInfo>*>(userdata);
                    if (eol || !info) return;

                    out->second.index = info->index;
                    if (info->name) out->second.name = info->name;
                    if (info->active_profile && info->active_profile->name) {
                        out->second.activeProfile = info->active_profile->name;
                    }

                    for (uint32_t i = 0; i < info->n_profiles; ++i) {
                        const auto& p = info->profiles[i];
                        if (p.name) {
                            out->second.profiles.emplace_back(
                                p.name,
                                p.description ? p.description : ""
                            );
                        }
                    }

                    out->first = true;
                },
                &card
            );

            if (!connection.Wait(operation))
                return std::nullopt;

            return card.first ? std::optional<CardInfo>(card.second) : std::nullopt;
    }

    int NativePipeSource::OpenWriter() const
    {
        const int fd = open(Receipt(*this).c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) return -1;
        struct stat opened{}, named{}, receipt{};
        if (fstat(fd, &opened) == 0 && lstat(fifo.c_str(), &named) == 0 && SameFifo(opened, named) && DetachFifo(*this, receipt) && SameFifo(opened, receipt))
            return fd;
        close(fd);
        return -1;
    }

    std::optional<NativePipeSource> PulseAudioClient::LoadPipeSource(const std::string& name, const std::string& session,
        const std::string& directory, const std::string& arguments)
    {
        TemporaryPulseConnection connection;
        if (!connection.Connect("MagicPodsCore-ModuleLoader")) return std::nullopt;
        const auto cookie = ServerCookie(connection);
        if (!cookie) return std::nullopt;

        if (const auto old = ReadSource(connection, name)) {
            // With the per-pair lock held, an old instance's FIFO is either
            // unlinked or still matches its hard-link receipt after partial setup.
            if (!IsSessionToken(old->session) || old->fifo != directory + "/" + old->session + ".fifo" ||
                !IsPipeModule(connection, old->owner) || !ReleasePipe(connection, {*cookie, old->owner, old->fifo}))
                return std::nullopt;
        }

        uint32_t index = PA_INVALID_INDEX;
        auto operation = pa_context_load_module(connection.Context, "module-pipe-source", arguments.c_str(),
            [](pa_context*, uint32_t value, void* user) { *static_cast<uint32_t*>(user) = value; }, &index);
        if (!connection.Wait(operation) || index == PA_INVALID_INDEX) return std::nullopt;
        const auto fifo = directory + "/" + session + ".fifo";
        // Pulse creates the FIFO itself. Record its inode before looking up
        // the source or opening the writer so a failed writer can be recovered.
        struct stat created{};
        if (lstat(fifo.c_str(), &created) < 0 || !S_ISFIFO(created.st_mode) || created.st_uid != geteuid())
            return std::nullopt;
        const NativePipeSource owner{*cookie, index, fifo};
        const auto guard = Receipt(owner);
        if (link(fifo.c_str(), guard.c_str()) < 0) {
            struct stat current{};
            if (lstat(fifo.c_str(), &current) == 0 && SameFifo(created, current))
                Unload(connection, index);
            return std::nullopt;
        }
        const auto source = ReadSource(connection, name);
        if (!source || source->owner != index || source->session != session || source->fifo != fifo) {
            // This is the module just created on this same connection; a conflicting
            // source name may have caused Pulse to assign it a suffixed name.
            ReleasePipe(connection, owner);
            return std::nullopt;
        }
        return owner;
    }

    bool PulseAudioClient::CheckPipeSource(const NativePipeSource& owner, const std::string& name,
        const std::string& session, PipeSourceAction action)
    {
        TemporaryPulseConnection connection;
        if (!connection.Connect("MagicPodsCore-ModuleOwner") || !ReadOwnedSource(connection, name, session, &owner))
            return false;
        // A pa_context never reconnects. A server restart between verification and
        // unload fails this operation instead of transferring a numeric module ID.
        return action == PipeSourceAction::Verify || ReleasePipe(connection, owner);
    }

    std::optional<SourceMuteState> PulseAudioClient::GetOwnedSourceMute(const std::string& name, const std::string& session,
        const NativePipeSource* native)
    {
        TemporaryPulseConnection connection;
        if (session.empty() || !connection.Connect("MagicPodsCore-MicState")) return std::nullopt;
        const auto source = ReadOwnedSource(connection, name, session, native);
        if (!source) return std::nullopt;
        return SourceMuteState{source->index, source->muted};
    }

    bool PulseAudioClient::SetOwnedSourceMute(const std::string& name, const std::string& session,
        const NativePipeSource* native, uint32_t index, bool muted)
    {
        TemporaryPulseConnection connection;
        if (session.empty() || !connection.Connect("MagicPodsCore-MicMute")) return false;
        const auto source = ReadOwnedSource(connection, name, session, native);
        if (!source || source->index != index) return false;
        bool success = false;
        auto operation = pa_context_set_source_mute_by_index(connection.Context, index, muted,
            [](pa_context*, int result, void* userdata) { *static_cast<bool*>(userdata) = result != 0; }, &success);
        return connection.Wait(operation) && success;
    }

    bool PulseAudioClient::SetDefaultSource(const std::string& sourceName)
    {
        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-DefaultSource"))
            return false;

        bool success = false;
        auto operation = pa_context_set_default_source(
            connection.Context,
            sourceName.c_str(),
            [](pa_context*, int result, void* userdata)
            {
                *static_cast<bool*>(userdata) = result != 0;
            },
            &success);

        return connection.Wait(operation) && success;
    }

    std::optional<std::string> PulseAudioClient::GetDefaultSinkName()
    {
        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-DefaultSink"))
            return std::nullopt;

        std::optional<std::string> sinkName{};
        auto operation = pa_context_get_server_info(
            connection.Context,
            [](pa_context*, const pa_server_info* info, void* userdata)
            {
                if (info && info->default_sink_name)
                    *static_cast<std::optional<std::string>*>(userdata) = info->default_sink_name;
            },
            &sinkName);

        if (!connection.Wait(operation))
            return std::nullopt;
        return sinkName;
    }

    std::optional<SinkInfo> PulseAudioClient::GetSinkInfoByName(const std::string& name)
    {
        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-SinkInfo"))
            return std::nullopt;

        std::optional<SinkInfo> sink{};
        auto operation = pa_context_get_sink_info_by_name(
            connection.Context,
            name.c_str(),
            [](pa_context*, const pa_sink_info* info, int eol, void* userdata)
            {
                if (eol || !info)
                    return;

                SinkInfo out{};
                out.index = info->index;
                out.card = info->card;
                out.volume = info->volume;
                if (info->name)
                    out.name = info->name;
                if (const char* cardName = info->proplist ? pa_proplist_gets(info->proplist, "device.name") : nullptr)
                    out.cardName = cardName;
                if (info->active_port && info->active_port->name)
                    out.activePort = info->active_port->name;
                if (info->active_port)
                    out.activePortType = info->active_port->type;
                *static_cast<std::optional<SinkInfo>*>(userdata) = std::move(out);
            },
            &sink);

        if (!connection.Wait(operation))
            return std::nullopt;
        return sink;
    }

    std::vector<SinkInfo> PulseAudioClient::GetSinks()
    {
        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-SinkList"))
            return {};

        std::vector<SinkInfo> sinks{};
        auto operation = pa_context_get_sink_info_list(
            connection.Context,
            [](pa_context*, const pa_sink_info* info, int eol, void* userdata)
            {
                if (eol || !info)
                    return;

                SinkInfo out{};
                out.index = info->index;
                out.card = info->card;
                out.volume = info->volume;
                if (info->name)
                    out.name = info->name;
                if (const char* cardName = info->proplist ? pa_proplist_gets(info->proplist, "device.name") : nullptr)
                    out.cardName = cardName;
                if (info->active_port && info->active_port->name)
                    out.activePort = info->active_port->name;
                if (info->active_port)
                    out.activePortType = info->active_port->type;
                static_cast<std::vector<SinkInfo>*>(userdata)->push_back(std::move(out));
            },
            &sinks);

        if (!connection.Wait(operation))
            return {};
        return sinks;
    }

    bool PulseAudioClient::SetDefaultSink(const std::string& sinkName)
    {
        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-DefaultSink"))
            return false;

        bool success = false;
        auto operation = pa_context_set_default_sink(
            connection.Context,
            sinkName.c_str(),
            [](pa_context*, int result, void* userdata)
            {
                *static_cast<bool*>(userdata) = result != 0;
            },
            &success);

        return connection.Wait(operation) && success;
    }

    bool PulseAudioClient::MoveSinkInputs(uint32_t sourceSinkIndex, uint32_t destinationSinkIndex)
    {
        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-SinkInputMover"))
            return false;

        struct CallbackData
        {
            uint32_t SourceSinkIndex;
            std::vector<uint32_t> SinkInputIndexes{};
        } callbackData{sourceSinkIndex};

        auto listOperation = pa_context_get_sink_input_info_list(
            connection.Context,
            [](pa_context*, const pa_sink_input_info* info, int eol, void* userdata)
            {
                if (eol || !info)
                    return;

                auto& data = *static_cast<CallbackData*>(userdata);
                if (info->sink == data.SourceSinkIndex)
                    data.SinkInputIndexes.push_back(info->index);
            },
            &callbackData);

        if (!connection.Wait(listOperation))
            return false;

        bool allMoved = true;
        for (uint32_t sinkInputIndex : callbackData.SinkInputIndexes)
        {
            bool success = false;
            auto moveOperation = pa_context_move_sink_input_by_index(
                connection.Context,
                sinkInputIndex,
                destinationSinkIndex,
                [](pa_context*, int result, void* userdata)
                {
                    *static_cast<bool*>(userdata) = result != 0;
                },
                &success);

            if (!connection.Wait(moveOperation) || !success)
                allMoved = false;
        }

        return allMoved;
    }

    bool PulseAudioClient::SwitchOutput(const SinkInfo& source, const SinkInfo& destination)
    {
        if (source.name == destination.name)
            return true;

        if (!SetDefaultSink(destination.name))
        {
            Logger::Warn("Failed to set default audio output: %s", destination.name.c_str());
            return false;
        }

        if (!MoveSinkInputs(source.index, destination.index))
            Logger::Warn("Failed to move some audio streams to: %s", destination.name.c_str());

        Logger::Info("Audio output switched to: %s", destination.name.c_str());
        return true;
    }

    bool PulseAudioClient::SwitchCardToSpeakers(const CardInfo& card)
    {
        auto defaultSinkName = GetDefaultSinkName();
        if (!defaultSinkName.has_value())
            return false;

        auto currentSink = GetSinkInfoByName(defaultSinkName.value());
        if (!currentSink.has_value())
            return false;

        if (!currentSink->IsOnCard(card))
            return true;

        for (const auto& sink : GetSinks())
        {
            if (!sink.IsOnCard(card) && IsSpeaker(sink))
                return SwitchOutput(currentSink.value(), sink);
        }

        Logger::Warn("Failed to find speakers audio output");
        return false;
    }

    bool PulseAudioClient::SwitchToCard(const CardInfo& card)
    {
        auto defaultSinkName = GetDefaultSinkName();
        if (!defaultSinkName.has_value())
            return false;

        auto currentSink = GetSinkInfoByName(defaultSinkName.value());
        if (!currentSink.has_value())
            return false;

        for (const auto& sink : GetSinks())
        {
            if (sink.IsOnCard(card))
                return SwitchOutput(currentSink.value(), sink);
        }

        Logger::Warn("Failed to find card audio output: %s", card.name.c_str());
        return false;
    }

    bool PulseAudioClient::FadeSinkVolume(uint32_t sinkIndex, const pa_cvolume& from, const pa_cvolume& to)
    {
        if (!pa_cvolume_valid(&from) || !pa_cvolume_valid(&to) || from.channels != to.channels)
            return false;

        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-SinkVolume"))
            return false;

        constexpr int steps = 10;
        constexpr auto delay = std::chrono::milliseconds(25);

        for (int step = 1; step <= steps; step++)
        {
            pa_cvolume volume = from;
            for (uint8_t channel = 0; channel < volume.channels; channel++)
            {
                int64_t difference = static_cast<int64_t>(to.values[channel]) - from.values[channel];
                volume.values[channel] = static_cast<pa_volume_t>(from.values[channel] + difference * step / steps);
            }

            bool success = false;
            auto operation = pa_context_set_sink_volume_by_index(
                connection.Context,
                sinkIndex,
                &volume,
                [](pa_context*, int result, void* userdata)
                {
                    *static_cast<bool*>(userdata) = result != 0;
                },
                &success);

            if (!connection.Wait(operation) || !success)
                return false;

            if (step != steps)
                std::this_thread::sleep_for(delay);
        }

        return true;
    }

    std::optional<bool> PulseAudioClient::IsPipeWireServer()
    {
        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-ServerInfo"))
            return std::nullopt;
        std::optional<bool> result;
        auto operation = pa_context_get_server_info(connection.Context,
            [](pa_context*, const pa_server_info* info, void* userdata)
            {
                if (info && info->server_name)
                    *static_cast<std::optional<bool>*>(userdata) =
                        std::string_view{info->server_name}.find("PipeWire") != std::string_view::npos;
            }, &result);
        if (!connection.Wait(operation))
            return std::nullopt;
        return result;
    }

    std::optional<std::string> PulseAudioClient::GetSourceConsumer(const std::string& sourceName)
    {
        TemporaryPulseConnection connection{};
        if (!connection.Connect("MagicPodsCore-SourceMonitor"))
            return std::nullopt;

        uint32_t sourceIndex = PA_INVALID_INDEX;
        auto sourceOperation = pa_context_get_source_info_by_name(
            connection.Context,
            sourceName.c_str(),
            [](pa_context*, const pa_source_info* info, int eol, void* userdata)
            {
                if (!eol && info)
                    *static_cast<uint32_t*>(userdata) = info->index;
            },
            &sourceIndex);

        if (!connection.Wait(sourceOperation) || sourceIndex == PA_INVALID_INDEX)
            return std::nullopt;

        struct CallbackData
        {
            uint32_t SourceIndex;
            std::optional<std::string> Application{};
        } callbackData{sourceIndex};

        auto outputOperation = pa_context_get_source_output_info_list(
            connection.Context,
            [](pa_context*, const pa_source_output_info* info, int eol, void* userdata)
            {
                if (eol || !info)
                    return;

                auto& data = *static_cast<CallbackData*>(userdata);
                if (info->corked || info->source != data.SourceIndex || data.Application.has_value())
                    return;

                const char* application = info->proplist ? pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_NAME) : nullptr;
                if (application)
                    data.Application = application;
                else if (info->name)
                    data.Application = info->name;
                else
                    data.Application = "Unknown application";
            },
            &callbackData);

        if (!connection.Wait(outputOperation))
            return std::nullopt;
        return callbackData.Application;
    }

    std::string PulseAudioClient::GetNameFromMac(const std::string &mac)
    {
        std::string name = mac;
        std::replace(name.begin(), name.end(), ':', '_');
        std::transform(name.begin(), name.end(), name.begin(),
               [](unsigned char c){ return std::toupper(c); });

        return "bluez_card." + name;
    }

    void PulseAudioClient::MainLoop()
    {
        while(!stop){
            int retval = 0;
            pa_mainloop_iterate(ml, 1, &retval);
        }
    }

    bool PulseAudioClient::WaitReady(std::chrono::milliseconds timeout)
    {
        const auto start = std::chrono::steady_clock::now();
        while (true) {
            pa_mainloop_iterate(ml, 1, nullptr);
            const auto st = pa_context_get_state(ctx);
            if (st == PA_CONTEXT_READY) return true;
            if (st == PA_CONTEXT_FAILED || st == PA_CONTEXT_TERMINATED) return false;
            if (std::chrono::steady_clock::now() - start > timeout) return false;
        }
    }
    void PulseAudioClient::StopLoop()
    {
        if (!ready.load() || !ctx || !ml) return;
        stop.store(true);
        pa_mainloop_wakeup(ml);
        if (th.joinable()) th.join();
        Free();
    }

    void PulseAudioClient::Free()
    {
        if (ctx)
        {
            //pa_context_set_subscribe_callback(ctx, nullptr, nullptr);
            //pa_context_subscribe(ctx, PA_SUBSCRIPTION_MASK_NULL, nullptr, nullptr);
            
            pa_context_disconnect(ctx);
            pa_context_unref(ctx);
            ctx = nullptr;
        }
        if (ml)
        {
            pa_mainloop_free(ml);
            ml = nullptr;
        }
        ready.store(false);
    }
}
