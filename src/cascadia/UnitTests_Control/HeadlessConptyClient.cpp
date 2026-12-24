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

static int resizeFixture()
{
    wchar_t barrier[37]{};
    if (GetEnvironmentVariableW(L"GRID_OWNER_BARRIER", barrier, ARRAYSIZE(barrier)) != 36)
    {
        return 30;
    }
    const auto prefix = std::wstring{ L"Local\\WT.Grid." } + barrier;
    const auto ack = OpenEventW(EVENT_MODIFY_STATE, FALSE, (prefix + L".ack").c_str());
    const auto resume = OpenEventW(SYNCHRONIZE, FALSE, (prefix + L".resume").c_str());
    const auto input = GetStdHandle(STD_INPUT_HANDLE);
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!ack || !resume || !SetConsoleOutputCP(CP_UTF8) || !SetConsoleMode(input, ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_WINDOW_INPUT) ||
        !SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_WRAP_AT_EOL_OUTPUT))
    {
        return 31;
    }
    // A signal write is not evidence that OpenConsole applied the new size.
    // Wait for console input events, then check the application's actual grid.
    const auto sizeReached = [&](const int width) {
        const auto start = GetTickCount64();
        for (;;)
        {
            CONSOLE_SCREEN_BUFFER_INFO info{};
            if (!GetConsoleScreenBufferInfo(output, &info))
            {
                return false;
            }
            if (info.srWindow.Right - info.srWindow.Left + 1 == width && info.srWindow.Bottom - info.srWindow.Top + 1 == 40)
            {
                return true;
            }
            const auto elapsed = GetTickCount64() - start;
            INPUT_RECORD record{};
            DWORD read{};
            if (elapsed >= 5000 || WaitForSingleObject(input, static_cast<DWORD>(5000 - elapsed)) != WAIT_OBJECT_0 ||
                !ReadConsoleInputW(input, &record, 1, &read) || !read)
            {
                return false;
            }
        }
    };
    const auto park = [&] { return SetEvent(ack) && WaitForSingleObject(resume, 30000) == WAIT_OBJECT_0; };
    const auto roundTrip = [&] { return writeAll(output, "\x1b[3;9H\x1b[6n") && readReply(input, "\x1b[3;9R"); };
    if (!sizeReached(1000))
    {
        return 32;
    }
    // Keep the visible width at 999 cells, but force non-inline UTF-16
    // storage in every row. Never infer a byte ceiling from the cell count.
    std::string cluster{ "e" };
    for (int mark = 0; mark < 32; ++mark)
    {
        cluster.append("\xcc\x81");
    }
    cluster.append("\xe4\xb8\xad");
    std::string lines;
    for (int line = 0; line < 40; ++line)
    {
        lines.append(cluster).append(996, 'x').append("\r\n");
    }
    for (int batch = 0; batch < 251; ++batch)
    {
        if (!writeAll(output, lines))
        {
            return 33;
        }
    }
    const auto marker = "ROW-42:" + cluster + "\x1b]8;;https://example.invalid/resize\x1b\\link\x1b]8;;\x1b\\";
    if (!writeAll(output, marker) || !writeAll(output, "\x1b[?1049h") || !roundTrip() || !park())
    {
        return 34;
    }
    for (const int width : { 100, 500, 600, 100 })
    {
        if (!sizeReached(width) || !roundTrip() || !park())
        {
            return 35;
        }
    }
    if (!writeAll(output, "\x1b[?1049l") || !roundTrip() || !park())
    {
        return 36;
    }
    if (!sizeReached(1000) || !roundTrip() || !writeAll(output, "\x1b[2J\x1b[HRESIZED-42"))
    {
        return 37;
    }
    return 0;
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

    // A registry owner allocates WT_SESSION internally. Let the test create
    // its independent barrier before launch without choosing that session ID.
    wchar_t barrier[37]{};
    if (role == L"owner fixture" && GetEnvironmentVariableW(L"GRID_OWNER_BARRIER", barrier, ARRAYSIZE(barrier)) != 36)
    {
        return 17;
    }
    const auto prefix = std::wstring{ L"Local\\WT.Grid." } + (role == L"owner fixture" ? barrier : session);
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

    // The owner can subscribe only after the first barrier. This optional
    // event must not delay delivery of the remaining bytes.
    if (role == L"owner fixture" && !writeAll(output, "\x1b]2;owner-tail\x07"))
    {
        return 22;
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
    if (role == L"resize fixture")
    {
        const auto result = resizeFixture();
        if (result)
        {
            std::ofstream{ L"client-error.txt" } << "Resize client failed at stage " << result;
        }
        return result;
    }
    if (role == L"reader failure")
    {
        // This observation must not require a functioning output reader.
        char session[37]{};
        if (GetEnvironmentVariableA("WT_SESSION", session, ARRAYSIZE(session)) != 36)
        {
            return 23;
        }
        std::ofstream log{ L"reader-starts.txt", std::ios::app };
        log << session << ' ' << GetCurrentProcessId() << std::endl;
        return log ? 37 : 24;
    }
    if (role == L"row storage" || role == L"row overflow")
    {
        const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!SetConsoleOutputCP(CP_UTF8) || !SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_WRAP_AT_EOL_OUTPUT))
        {
            return 48;
        }
        // Each 64-column row spills its combining text and three color runs.
        // Split the base and combining code points across native writes.
        for (int i = 0; i < (role == L"row overflow" ? 3 : 2); ++i)
        {
            if (!writeAll(output, "\x1b[31mA") || !writeAll(output, "\xcc\x81\x1b[32mB\x1b[m\r\n"))
            {
                return 49;
            }
        }
        if (role == L"row overflow")
        {
            const std::string block(4096, 'x');
            for (int i = 0; i < 64; ++i)
            {
                if (!writeAll(output, block))
                {
                    return 50;
                }
            }
        }
        return writeAll(output, "END-ROW") ? 0 : 51;
    }
    if (role == L"retain image" || role == L"image overflow")
    {
        const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_WRAP_AT_EOL_OUTPUT) ||
            !writeAll(output, "BEFORE\x1b[H\x1bPq~\x1b\\"))
        {
            return 45;
        }
        if (role == L"image overflow")
        {
            const std::string block(4096, 'x');
            for (int i = 0; i < 64; ++i)
            {
                if (!writeAll(output, block))
                {
                    return 46;
                }
            }
        }
        return writeAll(output, "\x1b[HAFTER!") ? 0 : 47;
    }
    if (role == L"sequence boundary" || role == L"sequence overflow" || role == L"link overflow" || role == L"page switch")
    {
        const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_WRAP_AT_EOL_OUTPUT))
        {
            return 38;
        }
        if (!writeAll(output, "BEFORE"))
        {
            return 39;
        }
        std::string sequence;
        if (role == L"page switch")
        {
            // A coupled page switch needs backing for both pages, even
            // though the original page immediately becomes visible again.
            sequence = "\x1b[2 P\x1b[1 P";
        }
        else if (role == L"link overflow")
        {
            for (int i = 0; i < 4097; ++i)
            {
                sequence.append("\x1b]8;;https://example.invalid/link\x07");
            }
        }
        else
        {
            sequence = "\x1b]777;";
            sequence.resize(64 * 1024 - (role == L"sequence boundary" ? 1 : 0), 'v');
            sequence.push_back('\x07');
        }
        // Fragment at the client and keep sending more than a pipe's worth of
        // plain data. A refused stream must not strand this writer.
        for (size_t offset = 0; offset < sequence.size(); offset += 1021)
        {
            if (!writeAll(output, std::string_view{ sequence }.substr(offset, 1021)))
            {
                return 40;
            }
        }
        const std::string block(4096, 'x');
        for (int i = 0; i < 64; ++i)
        {
            if (!writeAll(output, block))
            {
                return 43;
            }
        }
        return writeAll(output, "\x1b[2J\x1b[HAFTER") ? 0 : 44;
    }
    if (role == L"final screen" || role == L"fill history")
    {
        const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
        if (!SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING | ENABLE_WRAP_AT_EOL_OUTPUT))
        {
            return 18;
        }
        if (role == L"fill history")
        {
            // Touch the 512 x (3584 history + 256 active) primary buffer.
            // Stay one column short to avoid implicit wrapping at the margin.
            std::string block;
            for (int line = 0; line < 32; ++line)
            {
                block.append(511, 'x').append("\r\n");
            }
            for (int batch = 0; batch < 120; ++batch)
            {
                if (!writeAll(output, block))
                {
                    return 20;
                }
            }
            return writeAll(output, "END-42") ? 0 : 21;
        }
        return writeAll(output, "\x1b[2J\x1b[3;5HABCDE\x1b[3;7Hxy") ? 0 : 19;
    }
    if (role != L"native fixture" && role != L"root fixture" && role != L"last client" && role != L"owner fixture")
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
    if (role != L"last client" && role != L"owner fixture")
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
