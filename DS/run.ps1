# iFFT MIDI DS を melonDS で起動する
#   .\run.ps1           … iFFTMIDI.nds を起動
#   .\run.ps1 -Build    … ビルドしてから起動

param([switch]$Build)

$ErrorActionPreference = 'Stop'

# melonDS の場所。環境変数 IFFTMIDI_MELONDS があればそれを使う (例: $env:IFFTMIDI_MELONDS = 'C:\melonDS\melonDS.exe')
$melon = if ($env:IFFTMIDI_MELONDS) { $env:IFFTMIDI_MELONDS } else { 'D:\hobby\DS\tools\melonDS\melonDS.exe' }
$rom   = Join-Path $PSScriptRoot 'iFFTMIDI.nds'

if ($Build) {
    & (Join-Path $PSScriptRoot 'build.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

if (-not (Test-Path $rom)) {
    Write-Error "ROM がありません。先に .\build.ps1 を実行してください: $rom"
}

Start-Process -FilePath $melon -ArgumentList "`"$rom`""
