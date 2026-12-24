// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <shellapi.h>

namespace Microsoft::Terminal
{
    // Requested visibility is not proof that Explorer installed a usable icon.
    // Keep it separately so disabling the preference can still recall windows
    // after a failed add. Retry on the next refresh, not in a busy loop.
    class NotificationIconRegistration final
    {
    public:
        bool Registered() const noexcept { return _registered; }
        void TaskbarCreated() noexcept { _registered = false; }

        // True only when the host needs to recall previously hidden windows.
        [[nodiscard]] bool Update(bool requested, auto&& notify)
        {
            const bool recall = _requested && !requested;
            _requested = requested;
            if (requested && !_registered)
            {
                if (notify(NIM_ADD))
                {
                    _registered = notify(NIM_SETVERSION) != FALSE;
                    if (!_registered)
                    {
                        // We handle only NOTIFYICON_VERSION_4 events.
                        notify(NIM_DELETE);
                    }
                }
            }
            else if (!requested && _registered)
            {
                notify(NIM_DELETE);
                _registered = false;
            }
            return recall;
        }

    private:
        bool _requested{};
        bool _registered{};
    };
}
