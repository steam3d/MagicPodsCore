// SPDX-License-Identifier: GPL-3.0
#include "MuteChime.h"

#include <pulse/pulseaudio.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cctype>
#include <memory>
#include <numbers>
#include <string_view>

namespace MagicPodsCore {
namespace {
using namespace std::chrono_literals;
constexpr unsigned Rate = 24000;
constexpr unsigned Note = 1584;
constexpr unsigned Gap = 336;

auto Samples(bool muted) {
    std::array<int16_t, (2 * Note + Gap) * 2> pcm{};
    for (unsigned note = 0; note < 2; ++note) {
        const double frequency = (note == 0) == muted ? 660.0 : 440.0;
        for (unsigned i = 0; i < Note; ++i) {
            const double edge = std::min({i, Note - 1 - i, 168u}) / 168.0;
            const double envelope = 0.5 * (1 - std::cos(std::numbers::pi * edge));
            const auto sample = static_cast<int16_t>(std::lround(2050 * envelope *
                std::sin(2 * std::numbers::pi * frequency * i / Rate)));
            const auto offset = 2 * (note * (Note + Gap) + i);
            pcm[offset] = pcm[offset + 1] = sample;
        }
    }
    return pcm;
}

struct Target {
    std::string cardName, sinkName;
    uint32_t card{PA_INVALID_INDEX}, sink{PA_INVALID_INDEX};
};

void SelectCard(pa_context*, const pa_card_info* info, int, void* userdata) {
    auto& target = *static_cast<Target*>(userdata);
    if (!info || !info->name || info->name != target.cardName)
        return;
    const char* profile = info->active_profile2 ? info->active_profile2->name :
                          info->active_profile ? info->active_profile->name : nullptr;
    if (profile && (std::string_view(profile).starts_with("a2dp-sink") ||
                    std::string_view(profile).starts_with("a2dp_sink")))
        target.card = info->index;
}

void SelectSink(pa_context*, const pa_sink_info* info, int, void* userdata) {
    auto& target = *static_cast<Target*>(userdata);
    if (!info || !info->name || target.card == PA_INVALID_INDEX || target.sink != PA_INVALID_INDEX)
        return;
    const char* cardName = pa_proplist_gets(info->proplist, "device.name");
    if (info->card != target.card) {
        if (info->card != PA_INVALID_INDEX)
            return;
        const auto mac = target.cardName.substr(std::string_view("bluez_card.").size());
        const std::string_view name = info->name;
        if (!(cardName && cardName == target.cardName) &&
            !name.starts_with("bluez_output." + mac + ".") && !name.starts_with("bluez_sink." + mac + "."))
            return;
    }
    if (pa_channel_map_has_position(&info->channel_map, PA_CHANNEL_POSITION_FRONT_LEFT) &&
        pa_channel_map_has_position(&info->channel_map, PA_CHANNEL_POSITION_FRONT_RIGHT)) {
        target.sink = info->index;
        target.sinkName = info->name;
    }
}

// All callbacks and PulseAudio objects belong to this short-lived playback thread.
class Playback {
    std::stop_token stop;
    const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + 1500ms;
    std::unique_ptr<pa_mainloop, decltype(&pa_mainloop_free)> loop{pa_mainloop_new(), pa_mainloop_free};
    std::unique_ptr<pa_context, decltype(&pa_context_unref)> context{
        loop ? pa_context_new(pa_mainloop_get_api(loop.get()), "MagicPods microphone feedback") : nullptr,
        pa_context_unref};

    template<class Ready> bool Wait(Ready ready) {
        while (!stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
            if (!PA_CONTEXT_IS_GOOD(pa_context_get_state(context.get())))
                return false;
            if (ready())
                return true;
            if (pa_mainloop_iterate(loop.get(), 0, nullptr) < 0)
                return false;
            std::this_thread::sleep_for(2ms);
        }
        return false;
    }

    bool Finish(pa_operation* raw) {
        std::unique_ptr<pa_operation, decltype(&pa_operation_unref)> op{raw, pa_operation_unref};
        if (!op)
            return false;
        if (!Wait([&] { return pa_operation_get_state(op.get()) != PA_OPERATION_RUNNING; })) {
            pa_operation_cancel(op.get());
            return false;
        }
        return pa_operation_get_state(op.get()) == PA_OPERATION_DONE;
    }

public:
    explicit Playback(std::stop_token stop) : stop(stop) {}
    ~Playback() { if (context) pa_context_disconnect(context.get()); }

    bool Connect() {
        return context && pa_context_connect(context.get(), nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) >= 0 &&
               Wait([&] { return pa_context_get_state(context.get()) == PA_CONTEXT_READY; });
    }

    Target Find(std::string address) {
        std::replace(address.begin(), address.end(), ':', '_');
        std::transform(address.begin(), address.end(), address.begin(), [](unsigned char c) { return std::toupper(c); });
        Target target;
        target.cardName = "bluez_card." + address;
        if (Finish(pa_context_get_card_info_by_name(context.get(), target.cardName.c_str(), SelectCard, &target)) &&
            target.card != PA_INVALID_INDEX)
            Finish(pa_context_get_sink_info_list(context.get(), SelectSink, &target));
        return target;
    }

    void Play(const Target& target, bool muted) {
        if (target.sink == PA_INVALID_INDEX || target.sinkName.empty())
            return;
        const pa_sample_spec spec{PA_SAMPLE_S16NE, Rate, 2};
        std::unique_ptr<pa_proplist, decltype(&pa_proplist_free)> props{pa_proplist_new(), pa_proplist_free};
        pa_proplist_sets(props.get(), PA_PROP_MEDIA_ROLE, "event");
        pa_proplist_sets(props.get(), "node.dont-fallback", "true");
        pa_proplist_sets(props.get(), "node.dont-reconnect", "true");
        std::unique_ptr<pa_stream, decltype(&pa_stream_unref)> stream{
            pa_stream_new_with_proplist(context.get(), muted ? "Microphone muted" : "Microphone unmuted",
                                        &spec, nullptr, props.get()), pa_stream_unref};
        if (!stream)
            return;
        const auto flags = static_cast<pa_stream_flags_t>(PA_STREAM_DONT_MOVE | PA_STREAM_START_CORKED);
        if (pa_stream_connect_playback(stream.get(), target.sinkName.c_str(), nullptr, flags, nullptr, nullptr) < 0 ||
            !Wait([&] { return pa_stream_get_state(stream.get()) != PA_STREAM_CREATING; }) ||
            pa_stream_get_state(stream.get()) != PA_STREAM_READY ||
            pa_stream_get_device_index(stream.get()) != target.sink)
            return;

        const auto pcm = Samples(muted);
        if (pa_stream_write(stream.get(), pcm.data(), sizeof(pcm), nullptr, 0, PA_SEEK_RELATIVE) == 0 &&
            Finish(pa_stream_cork(stream.get(), 0, nullptr, nullptr)))
            Finish(pa_stream_drain(stream.get(), nullptr, nullptr));
        pa_stream_disconnect(stream.get());
    }
};
}

void MuteChime::Play(const std::string& deviceAddress, bool muted) {
    std::lock_guard lock(mutex);
    player = std::jthread{};
    try {
        player = std::jthread([deviceAddress, muted](std::stop_token stop) {
            Playback output(stop);
            if (output.Connect())
                output.Play(output.Find(deviceAddress), muted);
        });
    } catch (const std::system_error&) {
        // An optional feedback sound must not interrupt microphone capture.
    }
}

void MuteChime::Stop() {
    std::lock_guard lock(mutex);
    player = std::jthread{};
}
}
