# 配布用 ROM をリリースフォルダに置く
#   .\tools\make_release.ps1            … ビルドして release\iFFTMIDI_v<版>.nds を作り、release\SHA256SUMS.txt を作り直す
#   .\tools\make_release.ps1 -Force     … 同じ版の ROM がすでにあっても上書きする (ふつうは版を上げること)
# 版番号は arm9\source\version.h の IFFTMIDI_VERSION。説明 (release\README.md / README_JP.md) は手で書く。
# できた release\ は tools\make_publish.ps1 が公開用一式 (DS\release\) にそのまま入れる。

param([switch]$Force)

$ErrorActionPreference = 'Stop'
$proj = Split-Path $PSScriptRoot -Parent
$vh = Get-Content (Join-Path $proj 'arm9\source\version.h') -Raw
if ($vh -notmatch '#define IFFTMIDI_VERSION "([^"]+)"') { Write-Error 'version.h に IFFTMIDI_VERSION がありません' }
$ver = $Matches[1]

$rel = Join-Path $proj 'release'
New-Item -ItemType Directory -Force $rel | Out-Null
$dst = Join-Path $rel "iFFTMIDI_v$ver.nds"
if ((Test-Path $dst) -and -not $Force) { Write-Error "すでにあります: $dst (版を上げるか -Force)" }

# 試験用の #define が残っていないこと (試験のときはファイルの先頭に足すので、先頭 5 行を調べる。
# main.c の中ほどにある「#ifndef START_SONG / #define START_SONG 0」は正規の既定値)
$left = Select-String (Join-Path $proj 'arm9\source\*.c') -Pattern '^#define (START_\w+|STEAL_OLD|NOTEOFF_OLD|TEST_HOP_START|NO_SUBHOP|MIDI_SELFTEST)\b' |
    Where-Object { $_.LineNumber -le 5 }
if ($left) { $left | ForEach-Object { "$($_.Filename):$($_.LineNumber) $($_.Line)" }; Write-Error '試験用の #define が残っています' }

& (Join-Path $proj 'build.ps1')
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Copy-Item (Join-Path $proj 'iFFTMIDI.nds') $dst -Force

# チェックサムの一覧 (リリースフォルダの全 ROM)
$lines = Get-ChildItem $rel -Filter *.nds | Sort-Object Name | ForEach-Object {
    '{0}  {1}' -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLower(), $_.Name
}
[IO.File]::WriteAllLines((Join-Path $rel 'SHA256SUMS.txt'), $lines, (New-Object Text.UTF8Encoding($false)))

$f = Get-Item $dst
Write-Host ("リリース: {0}  ({1:N0} バイト)" -f $f.FullName, $f.Length) -ForegroundColor Green
$lines
