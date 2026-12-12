[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$tools = Join-Path $root 'tools'
New-Item -ItemType Directory -Force -Path $tools | Out-Null

function Get-VerifiedFile($Url, $Path, $Sha256) {
    if (Test-Path -LiteralPath $Path) {
        if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -eq $Sha256) { return }
        throw "Existing download has an unexpected SHA256: $Path"
    }
    Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $Path
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Sha256) {
        throw "Downloaded file has an unexpected SHA256: $Path"
    }
}

# Portable archives were checked first: Portapps currently packages 7.1.0
# and old 6.2.0. Use the latest supported Inno 6 release, 6.7.4,
# in its official portable mode instead. Source: jrsoftware/issrc/is-6_7_4/
# setup.iss + isportable.iss: no registry, file associations, shortcuts or uninstall.
$archive = Join-Path $tools 'innosetup-6.7.4.exe'
Get-VerifiedFile 'https://github.com/jrsoftware/issrc/releases/download/is-6_7_4/innosetup-6.7.4.exe' $archive 'a549929319f9120716677c685535ca4671e4b937b5fdc87e2585f32d8eb30e8c'
$portableDir = Join-Path $tools 'innosetup-6'
$arguments = '/PORTABLE=1 /CURRENTUSER /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /NOICONS /TASKS="" /DIR="{0}" /LOG="{1}"' -f $portableDir,(Join-Path $tools 'innosetup-portable-extract.log')
$process = Start-Process -FilePath $archive -ArgumentList $arguments -WindowStyle Hidden -Wait -PassThru
if ($process.ExitCode -ne 0) { throw 'Portable compiler extraction failed.' }
if (-not (Test-Path (Join-Path $portableDir 'ISCC.exe'))) { throw 'ISCC.exe missing.' }
if (Test-Path (Join-Path $portableDir 'unins000.exe')) { throw 'Unexpected non-portable tool deployment.' }
Write-Host 'Portable tools are ready in the project tools directory.'
