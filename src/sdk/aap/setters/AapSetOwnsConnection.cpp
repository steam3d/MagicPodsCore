// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#include "AapSetOwnsConnection.h"
#include "sdk/aap/enums/AapCmd.h"
#include "sdk/aap/enums/AapCmdSettings.h"

namespace MagicPodsCore
{
    AapSetOwnsConnection::AapSetOwnsConnection(bool owns) : AapRequest{"AapSetOwnsConnection"}, _owns{owns}
    {
    }

    std::vector<unsigned char> AapSetOwnsConnection::Request() const
    {
        return std::vector<unsigned char>{
            0x04, 0x00, 0x04, 0x00,
            static_cast<unsigned char>(AapCmd::Settings), 0x00,
            static_cast<unsigned char>(AapCmdSettings::OwnsConnection),
            static_cast<unsigned char>(_owns ? 0x01 : 0x00),
            0x00, 0x00, 0x00
        };
    }
}
