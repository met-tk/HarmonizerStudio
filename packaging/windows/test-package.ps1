[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
Set-Location -LiteralPath $root
$version = [regex]::Match((Get-Content CMakeLists.txt -Raw), 'project\(HarmonizerStudio VERSION (\d+\.\d+\.\d+)').Groups[1].Value
$future = ([version]$version).Major.ToString() + '.' + ([version]$version).Minor + '.' + (([version]$version).Build + 1)
$run = Join-Path $root ('build/package-tests-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
if (Test-Path -LiteralPath $run) { throw 'Test directory already exists.' }
$sandbox = Join-Path $run 'sandbox'
$temp = Join-Path $run 'temp'
New-Item -ItemType Directory -Path $run,$sandbox,$temp | Out-Null
$oldTemp = $env:TEMP
$oldTmp = $env:TMP
$env:TEMP = $temp
$env:TMP = $temp
$checks = [Collections.Generic.List[string]]::new()
function Assert-Check($Condition, $Message) {
    if (-not $Condition) { throw "FAIL: $Message" }
    $checks.Add("PASS: $Message")
    Write-Host "PASS: $Message"
}
function Invoke-CheckedProcess($File, $Arguments, $LogName, [bool]$Success = $true) {
    $process = Start-Process -FilePath $File -ArgumentList $Arguments -WindowStyle Hidden -PassThru
    if (-not $process.WaitForExit(45000)) { $process.Kill(); throw "Timed out: $LogName" }
    Assert-Check (($process.ExitCode -eq 0) -eq $Success) "$LogName exit code $($process.ExitCode)"
}
function Invoke-Setup($File, $Name, [bool]$Success = $true) {
    Invoke-CheckedProcess $File ('/SP- /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LANG=chinesesimp /LOG="{0}"' -f (Join-Path $run "$Name.log")) $Name $Success
}
function Wait-Uninstalled {
    # Inno's temporary uninstaller process removes its original after exiting.
    for ($i=0; $i -lt 50 -and (Test-Path -LiteralPath $app); $i++) { Start-Sleep -Milliseconds 100 }
    Assert-Check (-not (Test-Path -LiteralPath $app)) 'installed files and uninstaller completely removed'
}
try {
    $compiler = Join-Path $root 'tools/innosetup-6/ISCC.exe'
    $payload = Join-Path $root 'build/package-stage/payload'
    $icon = Join-Path $root 'build/HarmonizerStudio_artefacts/JuceLibraryCode/icon.ico'
    foreach ($testVersion in @($version,$future)) {
        & $compiler /Qp "/DAppVersion=$testVersion" "/DPayloadDir=$payload" "/DOutputDir=$run" "/DIconFile=$icon" "/DSandboxRoot=$sandbox" (Join-Path $PSScriptRoot 'HarmonizerStudio.iss')
        if ($LASTEXITCODE -ne 0) { throw 'Sandbox installer compilation failed.' }
    }
    $setup = Join-Path $run "HarmonizerStudio-$version-Setup-win64-sandbox.exe"
    $update = Join-Path $run "HarmonizerStudio-$future-Setup-win64-sandbox.exe"
    $app = Join-Path $sandbox 'app'
    $data = Join-Path $sandbox 'data/HarmonizerStudio'
    $uninstall = Join-Path $app 'unins000.exe'

    Invoke-Setup $setup 'fresh-install'
    Assert-Check (Test-Path (Join-Path $app 'Harmonizer Studio.exe')) 'fresh install contains executable'
    Assert-Check (-not (Test-Path (Join-Path $app 'portable.flag'))) 'installed edition has no portable marker'
    Assert-Check (Test-Path $uninstall) 'native uninstaller created'
    Assert-Check ((Get-Content (Join-Path $run 'fresh-install.log') -Raw) -notmatch 'Creating.*(registry|shortcut)') 'sandbox does not create registry entries or shortcuts'
    New-Item -ItemType Directory -Force -Path $data,(Join-Path $data 'workspaces'),(Join-Path $data 'drag_export'),(Join-Path $data 'scan-results') | Out-Null
    $settings = @('audio_settings.xml','general_settings.xml','language_settings.xml','theme_settings.xml','key_commands.xml','ui_state.xml','vst_paths.xml','vst_plugins.xml','vst_load_guard.xml','vst_pedal.txt','load_debug.log')
    foreach ($file in $settings) { Set-Content -LiteralPath (Join-Path $data $file) -Value 'keep across updates' }
    foreach ($file in @('ui_state_temp123abc.xml','storage-write-check_temp123abc.tmp','workspaces/preset.xml','drag_export/cache.mid','scan-results/result_temp123abc.xml')) {
        Set-Content -LiteralPath (Join-Path $data $file) -Value 'owned cache'
    }
    $sentinel = Join-Path $sandbox 'my-project.reharm'
    Set-Content -LiteralPath $sentinel -Value 'user project - preserve'
    $before = (Get-FileHash -LiteralPath (Join-Path $data 'ui_state.xml')).Hash
    Invoke-Setup $setup 'repair'
    Invoke-Setup $update 'upgrade'
    Assert-Check ((Get-FileHash -LiteralPath (Join-Path $data 'ui_state.xml')).Hash -eq $before) 'upgrade and repair preserve settings'
    Assert-Check ((Get-Content (Join-Path $app 'install-info.ini') -Raw) -match "Version=$([regex]::Escape($future))") 'upgrade records newer installer version'
    Assert-Check (@(Get-ChildItem -LiteralPath $app -Filter 'unins*.exe').Count -eq 1) 'upgrade reuses one uninstaller'
    Invoke-Setup $setup 'downgrade-blocked' $false
    Assert-Check ((Get-Content (Join-Path $app 'install-info.ini') -Raw) -match "Version=$([regex]::Escape($future))") 'blocked downgrade leaves installation unchanged'

    $mutex = [Threading.Mutex]::new($false, 'Local\HarmonizerStudio.Application.23D07A9A')
    try {
        Invoke-Setup $update 'running-app-blocked' $false
        Invoke-Setup $uninstall 'running-uninstall-blocked' $false
        Assert-Check (Test-Path (Join-Path $app 'Harmonizer Studio.exe')) 'running app blocks uninstall without deleting files'
    } finally { $mutex.Dispose() }
    Invoke-Setup $uninstall 'clean-uninstall'
    Wait-Uninstalled
    Assert-Check (-not (Test-Path -LiteralPath $data)) 'settings, cache, presets and crash temporary files fully removed'
    Assert-Check ((Get-Content -LiteralPath $sentinel -Raw).Trim() -eq 'user project - preserve') 'user project outside app storage preserved'

    # Verify ownership-based deletion also preserves user files placed in Data.
    Invoke-Setup $setup 'preservation-install'
    New-Item -ItemType Directory -Force -Path $data | Out-Null
    Set-Content -LiteralPath (Join-Path $data 'my-song.reharm') -Value 'user project'
    Set-Content -LiteralPath (Join-Path $data 'my-midi.mid') -Value 'user MIDI'
    Set-Content -LiteralPath (Join-Path $data 'ui_state.xml') -Value 'app setting'
    Invoke-Setup $uninstall 'preservation-uninstall'
    Wait-Uninstalled
    Assert-Check ((Test-Path (Join-Path $data 'my-song.reharm')) -and (Test-Path (Join-Path $data 'my-midi.mid'))) 'user project and MIDI in data folder are preserved'
    Assert-Check (-not (Test-Path (Join-Path $data 'ui_state.xml'))) 'preserving user files does not leave app settings'
    Assert-Check ((Get-Content (Join-Path $run 'preservation-uninstall.log') -Raw).Contains('Preserving unrecognized')) 'preserved files are reported in uninstall log'

    New-Item -ItemType Directory -Force -Path $app | Out-Null
    Set-Content -LiteralPath (Join-Path $app 'portable.flag') -Value 'portable'
    Invoke-Setup $setup 'portable-overwrite-blocked' $false
    Assert-Check (-not (Test-Path $uninstall)) 'portable directory is protected against installer overwrite'
    Remove-Item -LiteralPath (Join-Path $app 'portable.flag')
    Set-Content -LiteralPath (Join-Path $app 'user-file.txt') -Value 'unrelated'
    Invoke-Setup $setup 'nonempty-directory-blocked' $false
    Assert-Check ((Get-Content (Join-Path $app 'user-file.txt') -Raw).Trim() -eq 'unrelated') 'unrelated directory files protected'

    $zip = Join-Path $root "dist/HarmonizerStudio-$version-Portable-win64.zip"
    $unpacked = Join-Path $run 'portable-unpacked'
    Expand-Archive -LiteralPath $zip -DestinationPath $unpacked
    $portable = Join-Path $unpacked "HarmonizerStudio-$version-Portable-win64"
    $exe = Join-Path $portable 'Harmonizer Studio.exe'
    $args = '--run-storage-tests --storage-test-root="{0}" --expect-storage-mode=portable' -f (Join-Path $run 'storage-test')
    $process = Start-Process -FilePath $exe -ArgumentList $args -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $run 'portable-storage.log') -RedirectStandardError (Join-Path $run 'portable-storage.err')
    if (-not $process.WaitForExit(45000)) { $process.Kill(); throw 'Storage test timeout' }
    Assert-Check ($process.ExitCode -eq 0) 'extracted portable ZIP passes storage self-test'
    Assert-Check (-not (Test-Path (Join-Path $run 'storage-test'))) 'storage test sandbox removed'
    Assert-Check ((Get-Content (Join-Path $run 'portable-storage.log') -Raw).Contains((Join-Path $portable 'Data'))) 'portable executable resolves data beside itself'

    $checks | Set-Content -LiteralPath (Join-Path $run 'RESULTS.txt') -Encoding UTF8
    Write-Host "All package lifecycle tests passed. Results: $run"
} finally {
    $env:TEMP = $oldTemp
    $env:TMP = $oldTmp
}
