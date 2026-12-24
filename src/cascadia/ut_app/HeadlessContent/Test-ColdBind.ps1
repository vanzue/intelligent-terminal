# Copyright (c) Microsoft Corporation.
# Licensed under the MIT license.

# Run from a native VS developer PowerShell. Never deploy or reuse a window.
[CmdletBinding()]
param([switch] $SkipBuild, [switch] $Mismatch, [ValidateRange(1, 24)][int] $Repeat = 1)

$ErrorActionPreference = 'Stop'
$platform = $env:VSCMD_ARG_TGT_ARCH
if ($platform -notin 'arm64', 'x64') { throw 'Use a native ARM64 or x64 Visual Studio developer shell.' }
$root = (Resolve-Path "$PSScriptRoot\..\..\..\..").Path
$bin = "$root\bin\$platform\Debug"
if (!$SkipBuild) {
    $options = @('/m:6', '/p:Configuration=Debug', "/p:Platform=$platform", "/p:PreferredToolArchitecture=$platform",
        '/p:GenerateAppxPackageOnBuild=false', '/verbosity:minimal', '/nodeReuse:false')
    & MSBuild.exe "$root\OpenConsole.slnx" '/t:Conhost\Host_EXE;Terminal\Window\WindowsTerminal' @options
    if ($LASTEXITCODE) { throw 'Base preview build failed.' }
    & MSBuild.exe "$root\OpenConsole.slnx" '/t:Terminal\TerminalApp' @options "/p:ForceImportAfterCppDefaultProps=$PSScriptRoot\ColdBind.props"
    if ($LASTEXITCODE) { throw 'Instrumented test build failed.' }
}

$exports = & dumpbin.exe /nologo /exports "$bin\ColdBind\TerminalApp\TerminalApp.dll"
if ($LASTEXITCODE -or !($exports -match '\bColdBindObservations\b')) { throw 'Missing observation block in the test host.' }

for ($i = 0; $i -lt $Repeat; ++$i) {
    $exe = & "$PSScriptRoot\New-HeadlessPreview.ps1" -SkipBuild
    $layout = Split-Path $exe
    if ($exe -notmatch '\\HeadlessPreview-[0-9a-f]{12}\\WindowsTerminal\.exe$' -or (Split-Path $layout) -ne $bin -or
        !(Test-Path "$layout\.headless-preview") -or !(Test-Path "$layout\.portable") -or (Test-Path "$layout\settings\state.json")) {
        throw 'Expected a newly created disposable layout.'
    }
    Write-Host "Cold bind $($i + 1): $layout"
    New-Item -ItemType File "$layout\.cold-bind-test" | Out-Null
    try {
        if ($Mismatch) { New-Item -ItemType File "$layout\.cold-bind-mismatch" | Out-Null }
        foreach ($module in 'TerminalApp', 'Microsoft.Terminal.Control', 'TerminalConnection') {
            $source = "$bin\ColdBind\$module\$module.dll"
            $target = "$layout\$module.dll"
            if ((Get-FileHash $target).Hash -eq (Get-FileHash $source).Hash) { throw "Expected a distinct test DLL: $module" }
            Copy-Item $source $target -Force
        }
        Push-Location $layout
        try {
            & cl.exe /nologo /EHsc /std:c++20 /W4 /WX /MT "$root\src\cascadia\UnitTests_Control\HeadlessConptyClient.cpp" /Fe:HeadlessConptyClient.exe
            if ($LASTEXITCODE) { throw 'Failed to build the fixed client.' }
        } finally { Pop-Location }
        $settingsPath = "$layout\settings\settings.json"
        $config = Get-Content $settingsPath -Raw | ConvertFrom-Json -AsHashtable
        $config.initialCols = 130
        $config.initialRows = 45
        $config.profiles.list[0].padding = '0'
        $config.profiles.list[0].scrollbarState = 'hidden'
        $config.profiles.list[0].font = @{ face = 'Consolas'; size = 10 }
        $config | ConvertTo-Json -Depth 6 | Set-Content -Encoding utf8NoBOM $settingsPath
        & "$PSScriptRoot\Test-HeadlessPreview.ps1" -Executable $exe -ColdBind
    } finally {
        if ((Test-Path "$layout\.cold-bind-test") -and !(Get-Process -Name WindowsTerminal, HeadlessConptyClient, OpenConsole -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -like "$layout\*" })) {
            Remove-Item -LiteralPath $layout -Recurse -Force
        }
    }
}
