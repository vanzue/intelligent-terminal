// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

// Native console client for Run-HeadlessConpty.ps1. No terminal emulation here:
// the only proof of a reply is reading it from the real console input handle.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

static bool writeAll(HANDLE output, std::string_view data)
{
    while (!data.empty())
    {
        DWORD written{};
        if (!WriteFile(output, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) || !written)
        {
            return false;
        }
        data.remove_prefix(written);
    }
    return true;
}

static bool readReply(HANDLE input, std::string_view expected)
{
    while (!expected.empty())
    {
        std::array<char, 64> data{};
        DWORD read{};
        if (!ReadFile(input, data.data(), static_cast<DWORD>(data.size()), &read, nullptr) || !read ||
            !expected.starts_with(std::string_view{ data.data(), read }))
        {
            return false;
        }
        expected.remove_prefix(read);
    }
    return true;
}

static int run(const std::filesystem::path& self, std::wstring_view role)
{
    wchar_t session[37]{};
    wchar_t sentinel[16]{};
    constexpr std::wstring_view expectedProbe = L"120x40";
    if (!std::filesystem::equivalent(std::filesystem::current_path(), self.parent_path()) ||
        GetEnvironmentVariableW(L"WT_SESSION", session, ARRAYSIZE(session)) != 36 ||
        GetEnvironmentVariableW(L"GRID_PROBE", sentinel, ARRAYSIZE(sentinel)) != expectedProbe.size() || std::wstring_view{ sentinel } != expectedProbe)
    {
        return 1;
    }

    constexpr std::wstring_view literal = L"%SystemRoot%";
    if (GetEnvironmentVariableW(L"GRID_LITERAL", sentinel, ARRAYSIZE(sentinel)) != literal.size() || std::wstring_view{ sentinel } != literal ||
        GetEnvironmentVariableW(L"TMP", sentinel, ARRAYSIZE(sentinel)) != 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND)
    {
        return 13;
    }
    SetLastError(ERROR_SUCCESS);
    if (GetEnvironmentVariableW(L"GRID_EMPTY", sentinel, ARRAYSIZE(sentinel)) != 0 || GetLastError() != ERROR_SUCCESS)
    {
        return 14;
    }

    const auto prefix = std::wstring{ L"Local\\WT.Grid." } + session;
    const auto acknowledged = OpenEventW(EVENT_MODIFY_STATE, FALSE, (prefix + L".ack").c_str());
    const auto resume = OpenEventW(SYNCHRONIZE, FALSE, (prefix + L".resume").c_str());
    if (!acknowledged || !resume)
    {
        return 2;
    }

    const auto input = GetStdHandle(STD_INPUT_HANDLE);
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (!GetConsoleScreenBufferInfo(output, &info) || info.srWindow.Right - info.srWindow.Left + 1 != 120 ||
        info.srWindow.Bottom - info.srWindow.Top + 1 != 40 || !SetConsoleOutputCP(CP_UTF8) ||
        !SetConsoleMode(input, ENABLE_VIRTUAL_TERMINAL_INPUT) ||
        !SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
    {
        return 3;
    }

    if (role != L"last client")
    {
        if (!writeAll(output, "\x1b]2;fixture\x07\x1b[2J\x1b[3;5HABCDE\x1b[3;7Hxy\x1b[6n"))
        {
            return 4;
        }
        if (!readReply(input, "\x1b[3;9R"))
        {
            return 5;
        }
    }

    // Stay silent while the test samples the live grid. The events are not VT.
    if (!SetEvent(acknowledged) || WaitForSingleObject(resume, 10000) != WAIT_OBJECT_0)
    {
        return 6;
    }
    CloseHandle(acknowledged);
    CloseHandle(resume);

    if (role == L"root fixture")
    {
        // Ordinary console inheritance: leave a second client attached when
        // the root exits. The test releases that client at a separate barrier.
        auto command = L"\"" + self.wstring() + L"\" \"last client\"";
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(self.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child))
        {
            return 10;
        }
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        return 0;
    }

    // A duplicate of the first reply cannot satisfy the next query.
    if (!writeAll(output, "\x1b[4;10H\x1b[6n") || !readReply(input, "\x1b[4;10R"))
    {
        return 7;
    }

    // Twice the pipe capacity. Split U+4E2D at the client write boundary, then
    // exit immediately after the last marker without a flush or sleep.
    std::string block(4096, '~');
    for (int i = 0; i < 64; ++i)
    {
        block.front() = static_cast<char>('!' + i);
        if (!writeAll(output, block))
        {
            return 8;
        }
    }
    constexpr std::string_view tail = "\xb8\xad"
                                      "END-42";
    return writeAll(output, "\x1b[2J\x1b[H\xe4") && writeAll(output, tail) ? 0 : 9;
}

int wmain(int argc, wchar_t** argv)
{
    const std::wstring_view role = argc >= 2 ? argv[1] : L"";
    if (role == L"fast exit")
    {
        return 37;
    }
    if (role != L"native fixture" && role != L"root fixture" && role != L"last client")
    {
        return 11;
    }
    std::wstring image(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, image.data(), static_cast<DWORD>(image.size()));
    if (!length || length == image.size())
    {
        return 12;
    }
    image.resize(length);
    const std::filesystem::path self{ image };
    if (!std::filesystem::equivalent(self, argv[0]))
    {
        return 15;
    }
    if (role != L"last client")
    {
        // The CRT's argv, not a reparse of GetCommandLineW, is the oracle.
        constexpr std::wstring_view expected[]{ L"", L"a b", L"\u4e2d\u6587", L"a\"b", LR"(C:\dir with space\)", LR"(slash\\\"quote)", L"%SystemRoot%", L"one;two", L"\t" };
        if (argc != static_cast<int>(std::size(expected)) + 2)
        {
            return 16;
        }
        for (size_t i = 0; i < std::size(expected); ++i)
        {
            if (expected[i] != argv[i + 2])
            {
                return static_cast<int>(20 + i);
            }
        }
    }
    const auto stage = run(self, role);
    if (stage)
    {
        // Keep errors out of the VT stream, including failures before the ack.
        std::ofstream{ self.parent_path() / L"client-error.txt" } << "Client failed at stage " << stage;
    }
    return stage;
}
