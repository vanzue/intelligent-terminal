// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

// A fixed, bounded workload for the opt-in portable preview. No shell,
// command execution, files or side channel: the UI reads the parsed grid.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <string_view>

int wmain(int argc, wchar_t** argv)
{
    const std::wstring_view mode = argc == 2 ? argv[1] : L"";
    if (mode != L"brief" && mode != L"long")
    {
        return 3;
    }
    const auto seconds = mode == L"brief" ? 10u : 900u;
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_WRAP_AT_EOL_OUTPUT))
    {
        return 1;
    }
    for (unsigned count = 1; count <= seconds; ++count)
    {
        char text[96]{};
        const auto length = sprintf_s(text, "\x1b[H\x1b[2KCounter %u    PID %lu", count, GetCurrentProcessId());
        DWORD written{};
        if (length <= 0 || !WriteFile(output, text, static_cast<DWORD>(length), &written, nullptr) || written != static_cast<DWORD>(length))
        {
            return 2;
        }
        Sleep(1000);
    }
    return 0;
}
