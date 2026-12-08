// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// License: GPL-3.0

#pragma once

#include "device/capabilities/Capability.h"

namespace MagicPodsCore
{
    // An external controller owns the mic and reports its live state separately.
    // This marker has no AAP subscriptions, audio client or persistent settings.
    class ExternalHighResolutionMicrophoneCapability final : public Capability
    {
    public:
        ExternalHighResolutionMicrophoneCapability() : Capability("highResolutionMicrophone", true)
        {
            isAvailable = true;
        }

    protected:
        nlohmann::json CreateJsonBody() override
        {
            return {{"external", true}};
        }
    };
}
