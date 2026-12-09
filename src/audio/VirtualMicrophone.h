// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// Based on the original implementation by Luan Ademi
// License: GPL-3.0

#pragma once

#include "AutomaticGainControl.h"
#include "pulseaudio/PulseAudioClient.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <sys/types.h>

namespace MagicPodsCore
{
    class VirtualMicrophoneOutput
    {
    private:
        int _fileDescriptor{-1};
        bool _socket;
        std::shared_ptr<std::atomic<int64_t>> _lastVoiceWrite;
        std::optional<AutomaticGainControl> _automaticGainControl{};

    public:
        VirtualMicrophoneOutput(int fd, bool socket, std::shared_ptr<std::atomic<int64_t>> lastVoiceWrite, bool useAutomaticGainControl);
        ~VirtualMicrophoneOutput();

        VirtualMicrophoneOutput(const VirtualMicrophoneOutput&) = delete;
        VirtualMicrophoneOutput& operator=(const VirtualMicrophoneOutput&) = delete;

        bool IsOpen() const;
        std::optional<float> Write(std::span<const int16_t> samples);
    };

    class VirtualMicrophone
    {
    private:
        std::shared_ptr<PulseAudioClient> _audioClient{};
        std::optional<NativePipeSource> _module{};
        int _directoryLock{-1};
        std::string _directory;
        std::string _fifoPath{};

        std::string _sourceName;
        std::string _sessionId;
        pid_t _publisher{-1};
        int _writer{-1};
        std::shared_ptr<std::atomic<int64_t>> _lastVoiceWrite;
        std::jthread _idleWriter;

        void StartPipeWire(uint32_t sampleRate, uint8_t channels);
        void StartWriter(uint32_t sampleRate, uint8_t channels, bool pipeWire);

    public:
        const std::string& GetSourceName() const { return _sourceName; }
        const std::string& GetSessionId() const { return _sessionId; }
        static constexpr auto Description = "MagicPods Virtual Mic";

        VirtualMicrophone(std::shared_ptr<PulseAudioClient> audioClient, uint32_t sampleRate, uint8_t channels, const std::string& address);
        ~VirtualMicrophone();

        VirtualMicrophone(const VirtualMicrophone&) = delete;
        VirtualMicrophone& operator=(const VirtualMicrophone&) = delete;

        bool IsOpen() const;
        std::optional<SourceMuteState> GetMute() const;
        bool SetMute(uint32_t index, bool muted) const;
        std::unique_ptr<VirtualMicrophoneOutput> OpenOutput(bool useAutomaticGainControl) const;
        std::optional<std::string> GetConsumer() const;
    };
}
