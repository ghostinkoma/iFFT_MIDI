# gm_extract (SoundFont → 音色データ) を Visual Studio の C++ コンパイラでビルドする
#   .\build_tool.ps1          … build\gm_extract.exe を作る
# 元: ghostinkoma/iFFT_MIDI tools/gm_voice_extract (MIT License)。DS 向けに音量の揃え方などを変更している。

$ErrorActionPreference = 'Stop'

$vcvars = 'C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) { Write-Error "vcvars64.bat が見つかりません: $vcvars" }

$src = Join-Path $PSScriptRoot 'src\main.cpp'
$out = Join-Path $PSScriptRoot 'build'
New-Item -ItemType Directory -Force $out | Out-Null

# vcvars64.bat で環境を作ってから cl を呼ぶ (cmd 経由)
$cmd = "`"$vcvars`" >nul && cl /nologo /O2 /std:c++17 /EHsc /utf-8 /Fe:`"$out\gm_extract.exe`" /Fo:`"$out\\`" `"$src`""
# vcvars64.bat が出す "vswhere.exe が見つからない" という警告 (無害) で止まらないようにする
$ErrorActionPreference = 'Continue'
cmd /c $cmd 2>$null
if ($LASTEXITCODE -ne 0) { Write-Host "ビルド失敗" -ForegroundColor Red; exit $LASTEXITCODE }
Write-Host "ビルド成功: $out\gm_extract.exe" -ForegroundColor Green
