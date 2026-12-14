// MagicPodsCore: https://github.com/steam3d/MagicPodsCore
// Copyright: 2020-2026 Aleksandr Maslov <https://magicpods.app> & Andrei Litvintsev <a.a.litvintsev@gmail.com>
// License: GPL-3.0

#pragma once

#include "AapRequest.h"

namespace MagicPodsCore
{
    // ---------------------------------------------------------------------------
    // 0  1  2  3  4  5  6  7  8  9  10
    //                      v
    // 04 00 04 00 09 00 06 01 00 00 00 Own connection
    // 04 00 04 00 09 00 06 00 00 00 00 Release connection ownership
    // ---------------------------------------------------------------------------
    class AapSetOwnsConnection : public AapRequest
    {
    private:
        bool _owns;

    public:
        explicit AapSetOwnsConnection(bool owns);
        std::vector<unsigned char> Request() const override;
    };
}
