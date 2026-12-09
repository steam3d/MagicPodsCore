// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// Based on the original implementation by Luan Ademi
// License: GPL-3.0

#include "VirtualMicrophone.h"
#include "Logger.h"
#include "StringUtils.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <future>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <iomanip>
#include <sstream>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace MagicPodsCore
{
    namespace
    {
        int64_t MonotonicMilliseconds()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        }
    }

    VirtualMicrophoneOutput::VirtualMicrophoneOutput(int fd, bool socket, std::shared_ptr<std::atomic<int64_t>> lastVoiceWrite,
                                                     bool useAutomaticGainControl)
        : _fileDescriptor{fd}, _socket{socket}, _lastVoiceWrite{std::move(lastVoiceWrite)}
    {
        if (useAutomaticGainControl)
            _automaticGainControl.emplace();
        else
            Logger::Info("Virtual microphone AGC is disabled");
    }

    VirtualMicrophoneOutput::~VirtualMicrophoneOutput()
    {
        if (_fileDescriptor >= 0)
            close(_fileDescriptor);
    }

    bool VirtualMicrophoneOutput::IsOpen() const
    {
        return _fileDescriptor >= 0;
    }

    std::optional<float> VirtualMicrophoneOutput::Write(std::span<const int16_t> samples)
    {
        if (!IsOpen())
            return std::nullopt;

        std::vector<int16_t> processed{};
        if (_automaticGainControl.has_value())
        {
            processed.assign(samples.begin(), samples.end());
            _automaticGainControl->Process(processed);
            samples = std::span<const int16_t>{processed};
        }

        float peak = 0.0f;
        for (const auto sample : samples)
            peak = std::max(peak, std::abs(static_cast<float>(sample) / 32768.0f));

        if (_lastVoiceWrite)
            _lastVoiceWrite->store(MonotonicMilliseconds());
        const auto* bytes = reinterpret_cast<const unsigned char*>(samples.data());
        size_t bytesLeft = samples.size_bytes();
        while (bytesLeft > 0)
        {
            const ssize_t written = _socket ? send(_fileDescriptor, bytes, bytesLeft, MSG_NOSIGNAL | MSG_DONTWAIT)
                                            : write(_fileDescriptor, bytes, bytesLeft);
            if (written < 0)
            {
                if (errno == EINTR)
                    continue;
                // Capture must stop promptly even if a game suspends its recording stream.
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    break;
                Logger::Error("Virtual microphone write failed: %s", strerror(errno));
                return std::nullopt;
            }
            bytes += written;
            bytesLeft -= written;
        }

        return peak;
    }

    void VirtualMicrophone::StartPipeWire(uint32_t sampleRate, uint8_t channels)
    {
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) < 0)
            return;

        // Bound pending voice data if a consumer pauses between Core's monitor polls.
        const int bufferBytes = static_cast<int>(sampleRate * channels * sizeof(int16_t) / 50);
        if (setsockopt(pair[1], SOL_SOCKET, SO_SNDBUF, &bufferBytes, sizeof(bufferBytes)) != 0)
        {
            close(pair[0]);
            close(pair[1]);
            return;
        }

        const std::string properties = "--properties={ media.class=Audio/Source node.name=" + _sourceName +
            " deck.mic.session=" + _sessionId + " node.description=\"MagicPods Virtual Mic\""
            " node.virtual=true priority.session=1 }";
        const std::string rate = "--rate=" + std::to_string(sampleRate);
        const std::string count = "--channels=" + std::to_string(channels);
        const char* map = channels == 1 ? "--channel-map=mono" : "--channel-map=stereo";
        const char* args[] = {"pw-cat", "--playback", "--raw", "--target=0", rate.c_str(),
            count.c_str(), map, "--format=s16", "--latency=20ms", properties.c_str(), "-", nullptr};

        const pid_t parent = getpid();
        _publisher = fork();
        if (_publisher == 0)
        {
            // Also release the node if Core is killed while PipeWire has it suspended.
            if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() != parent ||
                dup2(pair[0], STDIN_FILENO) < 0)
                _exit(126);
            close(pair[1]);
            if (pair[0] != STDIN_FILENO)
                close(pair[0]);
            execv("/usr/bin/pw-cat", const_cast<char* const*>(args));
            _exit(127);
        }
        close(pair[0]);
        if (_publisher < 0)
        {
            close(pair[1]);
            return;
        }
        _writer = pair[1];
    }

    void VirtualMicrophone::StartWriter(uint32_t sampleRate, uint8_t channels, bool pipeWire)
    {
        _lastVoiceWrite = std::make_shared<std::atomic<int64_t>>(0);
        std::promise<void> started;
        auto ready = started.get_future();
        _idleWriter = std::jthread([this, sampleRate, channels, pipeWire, started = std::move(started)]
                                   (std::stop_token stop) mutable {
            // Linux delivers PDEATHSIG when the thread that forked exits. The
            // source's thread lives across multiple AirPods transport sessions.
            if (pipeWire)
                StartPipeWire(sampleRate, channels);

            started.set_value();
            if (_writer < 0)
                return;

            // Keep the game recorder clocked and mixer controls responsive while
            // the AirPods are away. Decode resumes writing to this same input.
            const std::vector<int16_t> silence(sampleRate * channels / 50);
            const auto bytes = silence.size() * sizeof(int16_t);
            while (!stop.stop_requested())
            {
                if (MonotonicMilliseconds() - _lastVoiceWrite->load() >= 40)
                {
                    if (pipeWire)
                        send(_writer, silence.data(), bytes, MSG_NOSIGNAL | MSG_DONTWAIT);
                    else
                        write(_writer, silence.data(), bytes);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
        ready.get();
    }

    VirtualMicrophone::VirtualMicrophone(std::shared_ptr<PulseAudioClient> audioClient, uint32_t sampleRate,
                                         uint8_t channels, const std::string& address)
        : _audioClient{std::move(audioClient)}
    {
        if (address.size() != 17 || address.find_first_not_of("0123456789abcdefABCDEF:") != std::string::npos)
            return;
        _sourceName = "MagicPodsVirtualMic_" + address;
        std::replace(_sourceName.begin(), _sourceName.end(), ':', '_');
        std::ifstream uuid{"/proc/sys/kernel/random/uuid"};
        if (!(uuid >> _sessionId))
            return;

        const auto pipeWire = _audioClient->IsPipeWireServer();
        if (!pipeWire.has_value())
            return;
        if (*pipeWire)
        {
            if (access("/usr/bin/pw-cat", X_OK) != 0)
            {
                Logger::Error("PipeWire HD microphone requires /usr/bin/pw-cat");
                return;
            }
            StartWriter(sampleRate, channels, true);
            return;
        }

        // Native PulseAudio systems continue to use their pipe-source module.
        const char* runtime = std::getenv("XDG_RUNTIME_DIR");
        if (!runtime || !*runtime)
            return;
        _directory = std::string{runtime} + "/" + _sourceName;
        if (mkdir(_directory.c_str(), 0700) < 0 && errno != EEXIST) return;
        _directoryLock = open(_directory.c_str(), O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        struct stat directory{};
        if (_directoryLock < 0 || fstat(_directoryLock, &directory) < 0 || directory.st_uid != geteuid() ||
            (directory.st_mode & 077) != 0 || flock(_directoryLock, LOCK_EX | LOCK_NB) < 0) return;

        _fifoPath = _directory + "/" + _sessionId + ".fifo";
        struct stat existing{};
        if (lstat(_fifoPath.c_str(), &existing) == 0 || errno != ENOENT) return;
        std::ostringstream arguments;
        arguments << "source_name=" << _sourceName << " file=" << std::quoted(_fifoPath)
                  << " format=s16le rate=" << sampleRate << " channels=" << static_cast<unsigned>(channels)
                  << " channel_map=" << (channels == 1 ? "mono" : "front-left,front-right")
                  << " source_properties=\"device.description='" << Description << "' deck.mic.session='" << _sessionId << "'\"";
        _module = _audioClient->LoadPipeSource(_sourceName, _sessionId, _directory, arguments.str());
        if (_module) {
            _writer = _module->OpenWriter();
            if (_writer >= 0) StartWriter(sampleRate, channels, false);
        }
    }

    VirtualMicrophone::~VirtualMicrophone()
    {
        if (_idleWriter.joinable())
        {
            _idleWriter.request_stop();
            _idleWriter.join();
        }
        if (_writer >= 0)
            close(_writer);
        if (_publisher > 0)
        {
            // A suspended client can wait indefinitely for its next process callback.
            kill(_publisher, SIGKILL);
            while (waitpid(_publisher, nullptr, 0) == -1 && errno == EINTR) {}
        }
        if (_module)
            _audioClient->CheckPipeSource(*_module, _sourceName, _sessionId, PipeSourceAction::Unload);
        if (_directoryLock >= 0) close(_directoryLock);
    }

    std::optional<SourceMuteState> VirtualMicrophone::GetMute() const
    {
        if (!_module && _publisher <= 0) return std::nullopt;
        return _audioClient->GetOwnedSourceMute(_sourceName, _sessionId, _module ? &*_module : nullptr);
    }

    bool VirtualMicrophone::SetMute(uint32_t index, bool muted) const
    {
        if (!_module && _publisher <= 0) return false;
        return _audioClient->SetOwnedSourceMute(_sourceName, _sessionId, _module ? &*_module : nullptr, index, muted);
    }

    bool VirtualMicrophone::IsOpen() const
    {
        if (_publisher <= 0)
            return _module && _writer >= 0 && _audioClient->CheckPipeSource(*_module, _sourceName, _sessionId);
        siginfo_t info{};
        return waitid(P_PID, _publisher, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && !info.si_pid;
    }

    std::unique_ptr<VirtualMicrophoneOutput> VirtualMicrophone::OpenOutput(bool useAutomaticGainControl) const
    {
        int fd = fcntl(_writer, F_DUPFD_CLOEXEC, 3);
        if (fd < 0)
            return nullptr;
        return std::make_unique<VirtualMicrophoneOutput>(fd, _publisher > 0, _lastVoiceWrite, useAutomaticGainControl);
    }

    std::optional<std::string> VirtualMicrophone::GetConsumer() const
    {
        if (!IsOpen())
            return std::nullopt;
        return _audioClient->GetSourceConsumer(_sourceName);
    }
}
