# iFFT MIDI DS ビルドスクリプト
#   .\build.ps1          … ビルド (iFFTMIDI.nds を生成)
#   .\build.ps1 clean    … 生成物を削除
#   .\build.ps1 -j8      … make への引数はそのまま渡る

$ErrorActionPreference = 'Stop'

# MSYS2 の場所。環境変数 IFFTMIDI_MSYS2 があればそれを使う (例: $env:IFFTMIDI_MSYS2 = 'C:\msys64')
$msys = if ($env:IFFTMIDI_MSYS2) { $env:IFFTMIDI_MSYS2 } else { 'D:\hobby\DS\msys64' }
$bash = Join-Path $msys 'usr\bin\bash.exe'
if (-not (Test-Path $bash)) {
    Write-Error "MSYS2 が見つかりません: $bash"
}

$env:MSYSTEM = 'UCRT64'
$env:CHERE_INVOKING = '1'   # bash をこのフォルダで起動させる

$makeArgs = $args -join ' '

Push-Location $PSScriptRoot
try {
    & $bash -lc "source /opt/wonderful/bin/wf-env && make $makeArgs"
    $code = $LASTEXITCODE
}
finally {
    Pop-Location
}

if ($code -ne 0) {
    Write-Host "ビルド失敗 (終了コード $code)" -ForegroundColor Red
    exit $code
}
if ($makeArgs -notmatch 'clean') {
    Write-Host "ビルド成功: $(Join-Path $PSScriptRoot 'iFFTMIDI.nds')" -ForegroundColor Green
}
