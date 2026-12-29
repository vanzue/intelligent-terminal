// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

// A fixed guide and B8/B9 line editor, not a shell. Let the console echo
// and edit the line. Never interpret, replay, persist or log its contents.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <array>
#include <chrono>
#include <string>
#include <string_view>
#include <thread>

static bool print(HANDLE output, std::wstring_view text)
{
    DWORD written{};
    return WriteConsoleW(output, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size();
}

int wmain(int argc, wchar_t** argv)
{
    const std::wstring_view mode = argc == 2 ? argv[1] : L"";
    const auto background = mode == L"background" || mode == L"background-guide";
    const auto shellGuide = mode == L"powershell-guide";
    const auto guide = shellGuide || mode == L"guide" || mode == L"background-guide";
    if (!guide && mode != L"pad" && mode != L"background")
    {
        return 1;
    }
    const auto input = GetStdHandle(STD_INPUT_HANDLE);
    const auto output = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!SetConsoleCP(CP_UTF8) || !SetConsoleOutputCP(CP_UTF8) ||
        !SetConsoleMode(input, ENABLE_EXTENDED_FLAGS | ENABLE_LINE_INPUT | (guide ? 0 : ENABLE_PROCESSED_INPUT | ENABLE_ECHO_INPUT)) ||
        !SetConsoleMode(output, ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT))
    {
        return 2;
    }
    if (shellGuide)
    {
        SetConsoleTitleW(L"U4 · PowerShell 使用说明");
        print(output, L"\r\n  U4  /  PowerShell 7 · 前台启动与后台运行\r\n\r\n"
                      L"  1   点标签栏「＋」直接打开 PowerShell，或按住 Alt 点「＋」分屏启动。\r\n"
                      L"      点「新建 PowerShell」只在后台启动。选中目标窗格，再点「分屏打开」。\r\n"
                      L"  2   输入 $x = 42 并回车。调整窗口大小，观察上方的列数和行数。\r\n"
                      L"      输入 [Console]::WindowWidth 核对宽度，再试试隐藏和恢复。\r\n"
                      L"  3   在窗格标题栏、标签右键菜单或会话行点「回到后台」。\r\n"
                      L"      换一个位置打开后输入  $PID; $x  核对状态。一次可显示一个会话。\r\n"
                      L"  4   关闭窗口会先解绑。再运行同一个入口，找回原来的会话。\r\n\r\n"
                      L"  输入 exit 后可查看末屏。关闭窗格或标签会终止对应会话。\r\n"
                      L"  这是本机真实的 PowerShell，不是沙箱。初始目录为本版的 Workspace。\r\n"
                      L"  每个会话限时 15 分钟，请勿用它运行重要任务。\r\n");
    }
    else if (guide && background)
    {
        SetConsoleTitleW(L"B9 · 后台终端");
        print(output, L"\r\n  B9  /  后台终端实验\r\n\r\n"
                      L"  1   新建后台终端，点「打开」进入新标签，或点「分屏打开」。\r\n"
                      L"  2   输入文字，不按 Enter。用窗格标题栏隐藏，再点「恢复」。\r\n"
                      L"  3   点「回到后台」移除视图，换一种方式打开同一行。\r\n"
                      L"  4   关窗口后重新运行同一个体验版，核对 PID、计时和输入。\r\n\r\n"
                      L"  最多 3 个练习，一次显示 1 个，每个限时 15 分钟。\r\n"
                      L"  关窗口会先解绑，关闭练习窗格或其标签会终止。退出应用后无法恢复。\r\n"
                      L"  仅供输入练习，不执行命令。请勿输入敏感信息。\r\n");
    }
    else if (guide)
    {
        SetConsoleTitleW(L"B8 · 使用说明");
        print(output, L"\r\n  B8  /  跨窗口输入实验\r\n\r\n"
                      L"  这里是说明页，不是命令行。请在「输入练习」标签页中打字。\r\n\r\n"
                      L"  1   输入一段文字，先不要按 Enter。\r\n"
                      L"  2   点击上方「解绑」，等待几秒，观察计时是否继续。\r\n"
                      L"  3   点击「新窗口继续」或「在此继续」，检查原文和 PID。\r\n"
                      L"  4   继续输入，按 Enter 换行。也可以试试选字、拖选和滚动。\r\n\r\n"
                      L"  关闭练习标签页、所在窗口或最后一个窗口会结束本次实验。\r\n"
                      L"  实验限时 15 分钟，不保存内容。请勿输入敏感信息。\r\n");
    }
    else if (!print(output, std::wstring{ background ? L"\r\n  B9" : L"\r\n  B8" } + L"  /  输入练习     PID " + std::to_wstring(GetCurrentProcessId()) +
                            L"\r\n  仅回显，不执行命令。输入文字后，可直接解绑并在新窗口继续。\r\n"
                            L"  请先确认或取消输入法候选词，再解绑。限时 15 分钟，请勿输入敏感信息。\r\n\r\n"))
    {
        return 3;
    }

    // Updating the title, rather than the grid, leaves an unfinished line
    // and the IME cursor alone. The counter advances even with no view.
    std::jthread heartbeat;
    if (!guide)
    {
        heartbeat = std::jthread([](std::stop_token stop) {
            const auto start = GetTickCount64();
            while (!stop.stop_requested())
            {
                const auto title = L"T+" + std::to_wstring((GetTickCount64() - start) / 1000) + L"s";
                if (!SetConsoleTitleW(title.c_str()))
                {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::seconds{ 1 });
            }
        });
    }

    std::array<wchar_t, 512> buffer{};
    for (unsigned line = 1;; ++line)
    {
        if (!guide && !print(output, L"  " + std::to_wstring(line) + L"  > "))
        {
            return 4;
        }
        DWORD read{};
        do
        {
            if (!ReadConsoleW(input, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) || !read)
            {
                return 0;
            }
        } while (buffer[read - 1] != L'\n');
    }
}
