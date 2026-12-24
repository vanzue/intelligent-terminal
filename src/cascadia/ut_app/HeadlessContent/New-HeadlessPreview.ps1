# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# Use a restored native VS developer PowerShell. This is an isolated Debug
# layout, not a package build, registration, or user settings migration.
[CmdletBinding()]
param([switch] $SkipBuild)

$ErrorActionPreference = 'Stop'
$platform = $env:VSCMD_ARG_TGT_ARCH
if ($platform -notin 'arm64', 'x64') { throw 'Use a native ARM64 or x64 Visual Studio developer shell.' }
$root = (Resolve-Path "$PSScriptRoot\..\..\..\..").Path
$bin = Join-Path $root "bin\$platform\Debug"
if (-not $SkipBuild) {
    & MSBuild.exe "$root\OpenConsole.slnx" '/t:Conhost\Host_EXE;Terminal\Window\WindowsTerminal' /m `
        /p:Configuration=Debug "/p:Platform=$platform" /p:GenerateAppxPackageOnBuild=false /verbosity:minimal /nodeReuse:false | Out-Host
    if ($LASTEXITCODE) { throw 'Preview build failed.' }
}

# Single-instance routing for unpackaged Terminal is scoped to the executable
# path and user. Never overwrite a running layout or an existing settings file.
$layout = (New-Item -ItemType Directory -Path "$bin\HeadlessPreview-$([guid]::NewGuid().ToString('N').Substring(0, 12))").FullName
$hostDir = Join-Path $bin 'WindowsTerminal'
Copy-Item "$hostDir\WindowsTerminal.exe", "$hostDir\*.dll", "$bin\OpenConsole.exe" $layout
foreach ($folder in 'TerminalApp', 'Microsoft.Terminal.Control', 'Microsoft.Terminal.Settings.Editor', 'Microsoft.Terminal.UI.Markdown') {
    Copy-Item "$hostDir\$folder" $layout -Recurse
}
$framework = (Get-Item "$root\packages\Microsoft.UI.Xaml.2.8.4\tools\AppX\$platform\Release\Microsoft.UI.Xaml.2.8.appx").FullName
& tar.exe -xf $framework -C $layout Microsoft.UI.Xaml.dll Microsoft.UI.Xaml resources.pri
if ($LASTEXITCODE) { throw 'Failed to extract the XAML runtime.' }
Move-Item "$layout\resources.pri" "$layout\framework.pri"
$pri = @("$layout\framework.pri")
foreach ($project in 'TerminalApp', 'TerminalAppLib', 'Microsoft.Terminal.Control', 'Microsoft.Terminal.Control.Lib',
    'Microsoft.Terminal.Settings.Model', 'Microsoft.Terminal.Settings.Model.Lib', 'Microsoft.Terminal.Settings.Editor',
    'Microsoft.Terminal.UI', 'Microsoft.Terminal.UI.Markdown', 'TerminalConnection') {
    $pri += (Get-Item "$bin\$project\*.pri").FullName
}
& "$root\build\scripts\Merge-PriFiles.ps1" -Path $pri -OutputPath "$layout\resources.pri" | Out-Host
if ($LASTEXITCODE -or !(Test-Path "$layout\resources.pri")) { throw 'Failed to merge preview resources.' }
Remove-Item "$layout\framework.pri"
Push-Location $layout
try {
    & cl.exe /nologo /EHsc /std:c++20 /W4 /WX /MT "$PSScriptRoot\HeadlessCounter.cpp" /Fe:HeadlessCounter.exe | Out-Host
    if ($LASTEXITCODE) { throw 'Failed to build the fixed counter client.' }
    Remove-Item .\HeadlessCounter.obj
} finally { Pop-Location }

New-Item -ItemType File "$layout\.portable", "$layout\.headless-preview" | Out-Null
New-Item -ItemType Directory "$layout\settings" | Out-Null
@{
    defaultProfile = '{0caa0dad-35be-5f56-a8ff-afceeeaa6101}'
    profiles = @{ list = @(@{ guid = '{0caa0dad-35be-5f56-a8ff-afceeeaa6101}'; name = 'Background preview'; historySize = 20; commandline = "$env:SystemRoot\System32\cmd.exe /d" }) }
    windowingBehavior = 'useAnyExisting'
    firstWindowPreference = 'persistedLayout'
    'warning.confirmOnClose' = 'never'
    'compatibility.allowHeadless' = $false
    alwaysShowNotificationIcon = $false
    minimizeToNotificationArea = $false
    initialCols = 110
    initialRows = 30
} | ConvertTo-Json -Depth 5 | Set-Content -Encoding utf8NoBOM "$layout\settings\settings.json"
'{"agentFreCompleted":true}' | Set-Content -Encoding utf8NoBOM "$layout\settings\state.json"
Join-Path $layout 'WindowsTerminal.exe'
