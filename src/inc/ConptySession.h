// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// Private to the terminal's static ConPTY library and its matching OpenConsole.
// The event belongs to the caller. It signals completion of the first console
// connection request, not application readiness, process exit or stream EOF.
namespace Microsoft::Console
{
    [[nodiscard]] HRESULT CreateSessionPseudoConsole(COORD size, HANDLE input, HANDLE output, DWORD flags, HANDLE clientConnected, HPCON* result);
}
