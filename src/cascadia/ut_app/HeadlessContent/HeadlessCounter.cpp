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
    const auto session = mode == L"session";
    if (mode != L"brief" && mode != L"long" && !session)
    {
        return 3;
    }
    // Only the session fixture consumes input. No echo: a receipt requires
    // the original application to see the exact key-down sequence, including
    // the CR supplied by the legacy page for each incoming LF.
    const auto input = GetStdHandle(STD_INPUT_HANDLE);
    if (session && !SetConsoleMode(input, ENABLE_EXTENDED_FLAGS))
    {
        return 4;
    }
    constexpr std::wstring_view expected = L"H\rK\rZ\r";
    constexpr const char* receipts[]{ "", " ACK-H", " ACK-K", " ACK-Z" };
    size_t offset{};
    const auto seconds = mode == L"brief" ? 10u : 900u;
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_WRAP_AT_EOL_OUTPUT))
    {
        return 1;
    }
    for (unsigned count = 1; count <= seconds; ++count)
    {
        if (session)
        {
            DWORD pending{};
            if (!GetNumberOfConsoleInputEvents(input, &pending))
            {
                return 5;
            }
            if (pending)
            {
                INPUT_RECORD events[32]{};
                DWORD read{};
                if (!ReadConsoleInputW(input, events, ARRAYSIZE(events), &read))
                {
                    return 6;
                }
                for (DWORD i = 0; i < read; ++i)
                {
                    const auto& event = events[i];
                    const auto& key = event.Event.KeyEvent;
                    if (event.EventType == KEY_EVENT && key.bKeyDown && key.uChar.UnicodeChar)
                    {
                        if (offset == expected.size() || key.wRepeatCount != 1 || key.uChar.UnicodeChar != expected[offset])
                        {
                            return 7;
                        }
                        ++offset;
                    }
                }
            }
        }
        char text[96]{};
        const auto length = sprintf_s(text, "\x1b[H\x1b[2KCounter %u    PID %lu%s", count, GetCurrentProcessId(), receipts[offset / 2]);
        DWORD written{};
        if (length <= 0 || !WriteFile(output, text, static_cast<DWORD>(length), &written, nullptr) || written != static_cast<DWORD>(length))
        {
            return 2;
        }
        Sleep(1000);
    }
    return 0;
}
