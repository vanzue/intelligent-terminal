// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <set>
#include <til/commandline.h>
#include <til/env.h>
#ifdef WT_TEST_COLD_BIND
#include "../ut_app/HeadlessContent/ColdBindPowerShell.h"
#endif

namespace winrt::Microsoft::Terminal::TerminalConnection::implementation
{
    // Internal transport for a trusted owner's already approved native request.
    // Never infer argv from a profile command, or retain mutable ValueSet data.
    struct NativeLaunch
    {
        using Settings = Windows::Foundation::Collections::ValueSet;
        using PropertyType = Windows::Foundation::PropertyType;

        hstring executable;
        hstring directory;
        com_array<hstring> arguments;
        til::env environment;
        uint32_t rows{};
        uint32_t columns{};

        explicit NativeLaunch(const Settings& settings)
        {
#ifdef WT_TEST_COLD_BIND
            // A distinct, closed recipe. Never accept an executable, arguments,
            // environment, working directory or shell text from this selector.
            if (settings.HasKey(ColdBindPowerShell::Selector))
            {
                THROW_HR_IF(E_INVALIDARG, settings.Size() != 2 || !_property(settings, L"applicationOutputOnly", PropertyType::Boolean).GetBoolean() || !_property(settings, ColdBindPowerShell::Selector, PropertyType::Boolean).GetBoolean());
                ColdBindPowerShell::Configure(*this);
                _validatePath(executable);
                _validatePath(directory);
                _prepareEnvironment();
                return;
            }
#endif
            constexpr std::wstring_view allowed[]{ L"applicationOutputOnly", L"nativeExecutable", L"nativeArguments", L"startingDirectory", L"nativeEnvironment", L"initialRows", L"initialCols" };
            for (const auto& item : settings)
            {
                const auto key = item.Key();
                THROW_HR_IF(E_INVALIDARG, std::ranges::find(allowed, std::wstring_view{ key }) == std::end(allowed));
            }
            executable = _property(settings, L"nativeExecutable", PropertyType::String).GetString();
            directory = _property(settings, L"startingDirectory", PropertyType::String).GetString();
            _validatePath(executable);
            _validatePath(directory);
            const std::filesystem::path image{ executable.c_str() };
            THROW_HR_IF(E_INVALIDARG, !til::equals_insensitive_ascii(image.extension().native(), L".exe"));
            const auto name = image.filename().native();
            // This profile does not negotiate shell or WSL argument semantics.
            for (const auto shell : { L"cmd.exe", L"powershell.exe", L"pwsh.exe", L"wsl.exe", L"bash.exe", L"wscript.exe", L"cscript.exe" })
            {
                THROW_HR_IF(E_INVALIDARG, til::equals_insensitive_ascii(name, shell));
            }
            rows = _property(settings, L"initialRows", PropertyType::UInt32).GetUInt32();
            columns = _property(settings, L"initialCols", PropertyType::UInt32).GetUInt32();
            THROW_HR_IF(E_INVALIDARG, !rows || !columns || rows > SHRT_MAX || columns > SHRT_MAX);
            _property(settings, L"nativeArguments", PropertyType::StringArray).GetStringArray(arguments);
            // Bound the input before allocating the encoded line. Backslashes
            // and quotes can increase its final length at process creation.
            size_t length = executable.size() + 2;
            for (const auto& argument : arguments)
            {
                THROW_HR_IF(E_INVALIDARG, _hasNul(argument) || argument.size() > MaxLength || length + argument.size() + 3 > MaxLength);
                length += argument.size() + 3;
            }

            // Rebuild the host baseline, not the invoking shell's environment.
            // Literal overrides must not use env::set_user_environment_var,
            // which expands variables and rewrites certain paths.
            _prepareEnvironment();
            if (settings.HasKey(L"nativeEnvironment"))
            {
                auto& vars = environment.as_map();
                com_array<hstring> changes;
                _property(settings, L"nativeEnvironment", PropertyType::StringArray).GetStringArray(changes);
                std::set<std::wstring, til::env_key_sorter> seen;
                for (const auto& change : changes)
                {
                    const std::wstring_view entry{ change };
                    const auto separator = entry.find(L'=');
                    const std::wstring key{ entry.substr(0, separator) };
                    THROW_HR_IF(E_INVALIDARG, key.empty() || _hasNul(entry) || entry.size() > MaxLength || _reserved(key) || !seen.insert(key).second);
                    if (separator == std::wstring_view::npos)
                    {
                        vars.erase(key); // A bare name removes; NAME= sets the empty string.
                    }
                    else
                    {
                        vars.insert_or_assign(key, std::wstring{ entry.substr(separator + 1) });
                    }
                }
            }
        }

        std::wstring EncodeCommandLine() const
        {
            std::wstring line;
            til::append_quoted_argument(line, executable);
            for (const auto& argument : arguments)
            {
                line.push_back(L' ');
                til::append_quoted_argument(line, argument);
                THROW_HR_IF(E_INVALIDARG, line.size() > MaxLength);
            }
            return line;
        }

    private:
        static constexpr size_t MaxLength = 32766; // CreateProcessW includes the terminating NUL.

        void _prepareEnvironment()
        {
            environment.regenerate();
            auto& vars = environment.as_map();
            std::erase_if(vars, [](const auto& item) { return _reserved(item.first); });
        }

        static Windows::Foundation::IPropertyValue _property(const Settings& settings, const hstring& key, PropertyType type)
        {
            const auto value = settings.TryLookup(key).try_as<Windows::Foundation::IPropertyValue>();
            THROW_HR_IF(E_INVALIDARG, !value || value.Type() != type);
            return value;
        }

        static bool _hasNul(std::wstring_view value) noexcept
        {
            return value.find(L'\0') != std::wstring_view::npos;
        }

        static void _validatePath(std::wstring_view path)
        {
            // Only local drive-rooted Windows paths in the first profile.
            THROW_HR_IF(E_INVALIDARG, path.size() < 3 || path.size() > MaxLength - 2 || _hasNul(path));
            THROW_HR_IF(E_INVALIDARG, !iswascii(path.front()) || !iswalpha(path.front()) || path[1] != L':' || path[2] != L'\\');
            THROW_HR_IF(E_INVALIDARG, path.find_first_of(L"\":*?<>|", 2) != std::wstring_view::npos);
        }

        static bool _reserved(std::wstring_view key) noexcept
        {
            for (const std::wstring_view prefix : { L"WT_", L"WTCLI_", L"WTA_", L"INTELLIGENT_TERMINAL", L"WSL" })
            {
                if (til::compare_ordinal_insensitive(key.substr(0, prefix.size()), prefix) == 0)
                {
                    return true;
                }
            }
            return false;
        }
    };
}
