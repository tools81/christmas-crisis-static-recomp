<#
  Builds the game and packs it for distribution:

    dist\ChristmasCrisis-<ver>\              the portable program folder
    dist\ChristmasCrisis-<ver>-win64.zip     portable zip (one top folder)
    dist\ChristmasCrisis-<ver>-Setup.exe     single-file installer (Inno Setup 6)

  The version comes from runtime\version.h.  Needs the disc image in rom\ to
  build (the program code is recompiled from it) and Inno Setup 6 for the
  installer (winget install JRSoftware.InnoSetup); without Inno Setup only the
  zip is made.

  Usage:  powershell -ExecutionPolicy Bypass -File tools\package.ps1 [-NoBuild]
#>
param([switch]$NoBuild)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$ver = (Select-String -Path runtime\version.h -Pattern '#define APP_VERSION\s+"([^"]+)"').Matches[0].Groups[1].Value
$exe = (Get-Content game.json -Raw | ConvertFrom-Json).exe_name + '.exe'
Write-Host "Packaging version $ver"

if (-not $NoBuild) {
    & cmd.exe /c "`"$root\build.bat`""
    if ($LASTEXITCODE -ne 0) { throw 'build failed' }
}
if (-not (Test-Path $exe)) { throw "$exe not found: build first" }

$dist = Join-Path $root 'dist'
$name = "ChristmasCrisis-$ver"
$stage = Join-Path $dist $name
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item $exe $stage
Copy-Item installer\README.txt $stage
Copy-Item installer\THIRD-PARTY-NOTICES.txt $stage

$zip = Join-Path $dist "$name-win64.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $stage -DestinationPath $zip
Write-Host "zip:       $zip"

$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
          "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
          "$env:ProgramFiles\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if ($iscc) {
    & $iscc /Q "/DAppVersion=$ver" "/DDistDir=$stage" "/O$dist" installer\xmascrisis.iss
    if ($LASTEXITCODE -ne 0) { throw 'Inno Setup failed' }
    Write-Host "installer: $(Join-Path $dist "$name-Setup.exe")"
} else {
    Write-Warning 'Inno Setup 6 not found: installer not built (winget install JRSoftware.InnoSetup)'
}
