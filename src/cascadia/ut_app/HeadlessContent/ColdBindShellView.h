// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

// Included only in the instrumented TerminalApp, never in a protocol adapter.
#include "ColdBindPowerShell.h"

namespace winrt::TerminalApp::implementation::ShellView
{
    inline std::wstring Title(const unsigned number, const bool workspace)
    {
        return fmt::format(L"{}PowerShell {}", workspace ? L"" : L"U5 · ", number);
    }

    inline ContentManager::IndependentStart Start(ContentManager& owner, const Microsoft::Terminal::Settings::Model::CascadiaSettings& settings, const unsigned number, const bool workspace)
    {
        // The automation peer reads StartingTitle. Give each view its shell's
        // name rather than inheriting the ordinary guide's profile title.
        const Microsoft::Terminal::Settings::Model::NewTerminalArgs appearance;
        appearance.TabTitle(Title(number, workspace));
        const auto control = Microsoft::Terminal::Settings::TerminalSettings::CreateWithNewTerminalArgs(settings, appearance).DefaultSettings();
        const Windows::Foundation::Collections::ValueSet recipe;
        recipe.Insert(L"applicationOutputOnly", box_value(true));
        recipe.Insert(ColdBindPowerShell::Selector, box_value(true));
        return owner.StartIndependent(*control, recipe, ColdBindPowerShell::Columns, ColdBindPowerShell::Rows);
    }

    // Exercise the instrumented DLL's closed recipe without starting any
    // processes. Neither a mixed selector nor the generic argv path may work.
    inline void CheckRecipe()
    {
        using namespace Microsoft::Terminal::TerminalConnection;
        const auto reject = [](const Windows::Foundation::Collections::ValueSet& recipe) {
            const ConptyConnection connection;
            try
            {
                connection.Initialize(recipe);
            }
            catch (const hresult_error& e)
            {
                THROW_HR_IF(E_UNEXPECTED, e.code() != E_INVALIDARG || connection.ProcessStarted());
                return;
            }
            THROW_HR(E_UNEXPECTED);
        };
        const Windows::Foundation::Collections::ValueSet recipe;
        recipe.Insert(L"applicationOutputOnly", box_value(true));
        recipe.Insert(ColdBindPowerShell::Selector, box_value(true));
        for (const auto field : { L"commandline", L"nativeExecutable", L"nativeArguments", L"startingDirectory", L"nativeEnvironment" })
        {
            recipe.Insert(field, box_value(L"unexpected"));
            reject(recipe);
            recipe.Remove(field);
        }
        recipe.Remove(ColdBindPowerShell::Selector);
        const auto image = ColdBindPowerShell::Image();
        recipe.Insert(L"nativeExecutable", box_value(hstring{ image.c_str() }));
        recipe.Insert(L"startingDirectory", box_value(hstring{ image.parent_path().c_str() }));
        recipe.Insert(L"initialRows", box_value(ColdBindPowerShell::Rows));
        recipe.Insert(L"initialCols", box_value(ColdBindPowerShell::Columns));
        const hstring args[]{ L"-NoProfile" };
        recipe.Insert(L"nativeArguments", Windows::Foundation::PropertyValue::CreateStringArray(args));
        reject(recipe);
    }

    // Only the smoke layout supplies the step button. No command or arguments
    // arrive from the driver. Step 1 deliberately leaves the line unsubmitted.
    inline void Step(const Microsoft::Terminal::Control::TermControl& view, const uint64_t generation, unsigned& step)
    {
        struct Input
        {
            uint64_t generation;
            const wchar_t* text;
            bool submit;
        };
        static constexpr Input sequence[]{
            { 2, L"$u2Id=[guid]::NewGuid().ToString('N');$u2Count=40;cd nested;Wait-U2 H", true },
            { 2, L"$u2Text='\u4e2d\u6587'", false },
            { 4, L";Wait-U2 W", true },
            { 6, L"[Console]::WriteLine(('U2-CHECK-'+$u2Text+'-'+$u2Count+'-'+(Split-Path $PWD -Leaf)+'-'+$u2Id))", true },
            { 6, L"Wait-U2 X;exit 37", true },
        };
        THROW_HR_IF(E_ILLEGAL_METHOD_CALL, step >= std::size(sequence) || generation != sequence[step].generation);
        const auto& input = sequence[step++];
        view.RawWriteString(input.text);
        if (input.submit)
        {
            THROW_HR_IF(E_FAIL, !view.RawWriteChar(L'\r', 0x1c, {}));
        }
    }

    // Display only a complete, sealed grid, on explicit request. Do not keep a
    // screen reference in the page or substitute the current active control.
    inline hstring FinalText(ContentManager& owner, const guid& id)
    {
        using namespace Microsoft::Terminal;
        com_ptr<Control::IFinalScreen> screen;
        THROW_IF_FAILED(owner.GetIndependentFinalScreen(id, screen.put()));
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_NO_DATA), !screen);
        Control::FinalScreenInfo info;
        THROW_IF_FAILED(screen->GetInfo(&info));
        THROW_HR_IF(E_UNEXPECTED, info.sessionId != id || info.drain != TerminalConnection::DrainStatus::Complete);
        // The sealed viewport is the one the shell actually left, not its
        // launch size or the dimensions of the window showing the result.
        THROW_HR_IF(E_BOUNDS, !info.columns || info.columns > SHRT_MAX || !info.rows || info.rows > SHRT_MAX);
        std::wstring text;
        std::vector<uint32_t> offsets(info.columns + 1);
        for (uint32_t row = 0; row < info.rows; ++row)
        {
            uint32_t readable{};
            BOOL wrapped{};
            wil::unique_any<HSTRING, decltype(&::WindowsDeleteString), ::WindowsDeleteString> line;
            THROW_IF_FAILED(screen->ReadRow(row, info.columns + 1, offsets.data(), &readable, &wrapped, line.addressof()));
            uint32_t length{};
            const auto buffer = WindowsGetStringRawBuffer(line.get(), &length);
            const std::wstring_view value{ buffer, length };
            text.append(wrapped ? value : value.substr(0, value.find_last_not_of(L' ') + 1));
            if (!wrapped && row + 1 != info.rows)
            {
                text.push_back(L'\n');
            }
        }
        return hstring{ text };
    }
}
