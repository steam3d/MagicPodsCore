// SPDX-License-Identifier: GPL-3.0
#include "PairMicrophones.h"

namespace MagicPodsCore
{
    bool PairMicrophone::WriteMute(const SourceMuteState& sourceState, bool muted)
    {
        if (!source || !audio || !audio->SetSourceMute(sourceState.index, muted)) return false;
        for (int attempt = 0; attempt < 5; ++attempt) {
            const auto current = audio->GetOwnedSourceMute(source->GetSourceName(), source->GetSessionId());
            if (!current || current->index != sourceState.index) return false;
            if (current->muted == muted) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }

    void PairMicrophone::RestoreOriginalMute()
    {
        if (lastMuteWrite && originalMute && audio && source) {
            const auto current = audio->GetOwnedSourceMute(source->GetSourceName(), source->GetSessionId());
            if (current && current->muted == *lastMuteWrite && current->muted != *originalMute)
                WriteMute(*current, *originalMute);
        }
        originalMute.reset();
        lastMuteWrite.reset();
    }

    void PairMicrophone::Close()
    {
        RestoreOriginalMute();
        source.reset();
        audio.reset();
        confirmedMute.reset();
        restoreOnOpen = false;
    }

    PairMicrophone::~PairMicrophone()
    {
        Close();
    }
}
