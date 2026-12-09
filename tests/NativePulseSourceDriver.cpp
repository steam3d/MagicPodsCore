// SPDX-License-Identifier: GPL-3.0
// Commands used by native-pulse-restart.py to keep one Core client across a server restart.
#include "audio/VirtualMicrophone.h"

#include <iostream>
#include <sstream>

using namespace MagicPodsCore;

int main()
{
    auto audio = std::make_shared<PulseAudioClient>();
    std::unique_ptr<VirtualMicrophone> mic;
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream input(line);
        std::string command, reply;
        input >> command;
        if (command == "create") {
            mic.reset();
            mic = std::make_unique<VirtualMicrophone>(audio, 64000, 1, "00:01:02:03:04:05");
            reply = mic->IsOpen() ? mic->GetSessionId() : "closed";
        } else if (command == "open") {
            reply = mic && mic->IsOpen() ? "yes" : "no";
        } else if (command == "drop") {
            mic.reset();
            reply = "ok";
        } else if (command == "mute") {
            uint32_t index;
            if (!(input >> index)) return 2;
            reply = mic && mic->SetMute(index, true) ? "yes" : "no";
        } else if (command == "read-mute") {
            const auto state = mic ? mic->GetMute() : std::nullopt;
            reply = state ? (state->muted ? "muted" : "live") : "unknown";
        } else if (command == "quit") {
            return 0;
        } else {
            return 2;
        }
        std::cout << "RESULT " << reply << std::endl;
    }
}
