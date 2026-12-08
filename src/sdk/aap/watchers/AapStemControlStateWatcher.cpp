// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#include "AapStemControlStateWatcher.h"
#include "sdk/aap/enums/AapCmd.h"

namespace MagicPodsCore
{
    AapStemControlStateWatcher::AapStemControlStateWatcher() : AapWatcher{"AapStemControlStateWatcher"}
    {
    }
    //TODO: check AirPods Max 2 response
    std::optional<AapStemControlState> AapStemControlStateWatcher::ParsePress(const std::vector<unsigned char>& data)
    {
        if (data.size() < 8 || data[0] != 4 || data[1] != 0 || data[2] != 4 || data[3] != 0 ||
            data[4] != static_cast<unsigned char>(AapCmd::StemPress) || data[5] != 0 ||
            !isValidAapStemControlPress(data[6]) || !isValidAapStemControlBud(data[7]))
            return std::nullopt;
        return AapStemControlState{static_cast<AapStemControlPress>(data[6]), static_cast<AapStemControlBud>(data[7])};
    }

    void AapStemControlStateWatcher::ProcessResponse(const std::vector<unsigned char>& data)
    {
        if (const auto state = ParsePress(data))
        {
            Logger::Debug("%s: %s, %s", _tag.c_str(), AapStemControlPressToString(state->Press).c_str(),
                AapStemControlBudToString(state->Bud).c_str());
            _event.FireEvent(*state);
        }
    }
}
