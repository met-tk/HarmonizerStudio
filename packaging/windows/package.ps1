[CmdletBinding()]
param([switch]$SkipBuild)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
Set-Location -LiteralPath $root

$versionMatch = [regex]::Match((Get-Content CMakeLists.txt -Raw), 'project\(HarmonizerStudio VERSION (\d+\.\d+\.\d+)')
if (-not $versionMatch.Success) { throw 'CMake project version is missing.' }
$version = $versionMatch.Groups[1].Value
$compiler = Join-Path $root 'tools/innosetup-6/ISCC.exe'
if (-not (Test-Path -LiteralPath $compiler)) { & "$PSScriptRoot/bootstrap-tools.ps1" }

if (-not $SkipBuild) {
    $cmakeCommand = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmakeCommand) { $cmake = $cmakeCommand.Source }
    else {
        $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
        if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Use an existing CMake/MSVC installation; no global tools are installed by this script.' }
        $vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        $cmake = Join-Path $vs 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
    }
    & $cmake -S $root -B (Join-Path $root 'build') -G 'Visual Studio 17 2022' -A x64
    if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }
    & $cmake --build (Join-Path $root 'build') --config Release --target HarmonizerStudio --parallel
    if ($LASTEXITCODE -ne 0) { throw 'Release build failed.' }
}

$exe = Join-Path $root 'build/HarmonizerStudio_artefacts/Release/Harmonizer Studio.exe'
$icon = Join-Path $root 'build/HarmonizerStudio_artefacts/JuceLibraryCode/icon.ico'
if (-not (Test-Path $exe) -or -not (Test-Path $icon)) { throw 'Release executable or SVG-derived icon is missing.' }
if ([Diagnostics.FileVersionInfo]::GetVersionInfo($exe).ProductVersion -ne $version) { throw 'Executable version does not match CMake.' }

$stage = Join-Path $root 'build/package-stage'
# Only delete this fixed, dedicated build staging directory, never a user path.
$resolvedStage = [IO.Path]::GetFullPath($stage)
if ($resolvedStage -ne [IO.Path]::GetFullPath((Join-Path $root 'build/package-stage'))) { throw 'Unsafe staging path.' }
if (Test-Path -LiteralPath $stage) {
    if ((Get-Item -LiteralPath $stage).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Staging path must not be a link.' }
    Remove-Item -LiteralPath $stage -Recurse -Force
}
$payload = Join-Path $stage 'payload'
$portable = Join-Path $stage "HarmonizerStudio-$version-Portable-win64"
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force -Path $payload,$dist | Out-Null
Copy-Item -LiteralPath $exe -Destination $payload
Copy-Item -LiteralPath (Join-Path $root 'HarmonizerStudio.svg') -Destination $payload
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'THIRD_PARTY_NOTICES.txt') -Destination $payload
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'licenses') -Destination $payload -Recurse
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'README.txt') -Destination $payload
Set-Content -LiteralPath (Join-Path $payload 'release-version.txt') -Value $version -Encoding ASCII
Copy-Item -LiteralPath $payload -Destination $portable -Recurse
Set-Content -LiteralPath (Join-Path $portable 'portable.flag') -Value 'Keep this file beside the executable to store all app settings in Data.' -Encoding ASCII
New-Item -ItemType Directory -Path (Join-Path $portable 'Data') | Out-Null

# Inno's standard wizard art uses the same icon rendered by JUCE from the SVG.
Add-Type -AssemblyName System.Drawing
$brandIcon = New-Object Drawing.Icon($icon, 256, 256)
function Write-WizardBitmap($Path, $Width, $Height, $LogoSize) {
    $bmp = New-Object Drawing.Bitmap($Width, $Height)
    $graphics = [Drawing.Graphics]::FromImage($bmp)
    try {
        $graphics.Clear([Drawing.Color]::FromArgb(247, 247, 245))
        $graphics.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        $left = [int](($Width - $LogoSize) / 2)
        $top = if ($Height -gt 100) { 48 } else { [int](($Height - $LogoSize) / 2) }
        $graphics.DrawIcon($brandIcon, (New-Object Drawing.Rectangle($left, $top, $LogoSize, $LogoSize)))
        if ($Height -gt 100) {
            $font = New-Object Drawing.Font('Segoe UI', 12, [Drawing.FontStyle]::Bold)
            try { $graphics.DrawString("HARMONIZER`nSTUDIO", $font, [Drawing.Brushes]::Black, 18, 210) }
            finally { $font.Dispose() }
        }
        $bmp.Save($Path, [Drawing.Imaging.ImageFormat]::Bmp)
    } finally { $graphics.Dispose(); $bmp.Dispose() }
}
try {
    Write-WizardBitmap (Join-Path $stage 'wizard.bmp') 164 314 140
    Write-WizardBitmap (Join-Path $stage 'wizard-small.bmp') 55 55 48
} finally { $brandIcon.Dispose() }

& $compiler "/DAppVersion=$version" "/DPayloadDir=$payload" "/DOutputDir=$dist" "/DIconFile=$icon" "/DWizardImageFile=$(Join-Path $stage 'wizard.bmp')" "/DWizardSmallImageFile=$(Join-Path $stage 'wizard-small.bmp')" (Join-Path $PSScriptRoot 'HarmonizerStudio.iss')
if ($LASTEXITCODE -ne 0) { throw 'Installer compilation failed.' }
$zip = Join-Path $dist "HarmonizerStudio-$version-Portable-win64.zip"
Compress-Archive -LiteralPath $portable -DestinationPath $zip -CompressionLevel Optimal -Force
$setup = Join-Path $dist "HarmonizerStudio-$version-Setup-win64.exe"
if (-not (Test-Path -LiteralPath $setup)) { throw 'Installer output is missing.' }
$hashLines = foreach ($artifact in @($zip,$setup)) {
    '{0}  {1}' -f (Get-FileHash -LiteralPath $artifact -Algorithm SHA256).Hash.ToLowerInvariant(), [IO.Path]::GetFileName($artifact)
}
$hashLines | Set-Content -LiteralPath (Join-Path $dist "HarmonizerStudio-$version-SHA256SUMS.txt") -Encoding ASCII
Write-Host "Created portable ZIP, installer and SHA256 checksums in $dist"
