# SoundFont から音色データを作り直し、arm9/source/voices/voice_table.c に取り込む
#   .\make_voices.ps1                         … 既定の SoundFont、新しい音量の揃え方
#   .\make_voices.ps1 -Loudness voice -Rate 22050 … 元のツールと同じ。結果は元データと完全に同じ
#   .\make_voices.ps1 -Sf2 D:\path\to\x.sf2   … 別の SoundFont
# ドラムのデータ (drum_data.c) は変えない。

param(
    [string]$Sf2 = 'D:\hobby\midi\gm_voice_extract\GeneralUser-GS.sf2',
    [ValidateSet('program', 'voice')][string]$Loudness = 'program',
    [int]$Rate = 32728,     # 解析のサンプルレート (DS の出力と同じにする。元のツールは 22050)
    # 1 音ごとに取る楽器 (GM プログラム番号 0 始まり)。ピアノ (0〜7) は常に 1 音ごと。空にすると元どおり
    #   既定は全部 (8〜127)。倍音データは ROM のファイル (nitrofs/voices_harm.bin) に置き、曲で使う楽器だけ RAM に読むので容量の心配はない
    [string]$Dense = '8-127'
)

$ErrorActionPreference = 'Stop'
$tool = $PSScriptRoot
$proj = Split-Path (Split-Path $tool -Parent) -Parent
$exe  = Join-Path $tool 'build\gm_extract.exe'
$out  = Join-Path $tool "out_$Loudness"

if (-not (Test-Path $exe)) { & (Join-Path $tool 'build_tool.ps1') }
if (-not (Test-Path $Sf2)) { Write-Error "SoundFont が見つかりません: $Sf2" }

$extra = @()
if ($Dense) { $extra = @('--dense-programs', $Dense) }
& $exe $Sf2 --out $out --drum-rate 22050 --loudness $Loudness --sr $Rate --no-drums @extra
if ($LASTEXITCODE -ne 0) { Write-Error "gm_extract 失敗" }

$u = New-Object Text.UTF8Encoding($false)
$t = [IO.File]::ReadAllText((Join-Path $out 'voice_table.cpp'), $u)
$t = $t.Replace('#include "voices/voice_table.h"', '#include "voice_table.h"')
$hdr = "// voice_table.c - GM 音色データ (自動生成。手で編集しない)`n" +
       "// 元リポジトリ ghostinkoma/iFFT_MIDI の gm_voice_extract を DS 向けに改造した tools/gm_extract で生成 (MIT License)。`n" +
       "//   SoundFont: $Sf2`n" +
       "//   音量の揃え方: $Loudness / 解析のサンプルレート: $Rate Hz / 1 音ごとに取る楽器: $Dense`n" +
       "//   作り直し: tools\gm_extract\make_voices.ps1`n"
# 倍音データ (VOICE_HARM_DATA / VOICE_HARM_LATE) は C から外し、ROM のファイル (NitroFS) にする。DS は曲ごとに必要な分だけ読む
$t = [regex]::Replace($t, '(?s)const int16_t VOICE_HARM_DATA\[\] = \{.*?\n\};\r?\n', "// VOICE_HARM_DATA は nitrofs/voices_harm.bin に移した (voice_bank.c が曲ごとに読む)`n")
Copy-Item (Join-Path $out 'voices_harm.bin') (Join-Path $proj 'nitrofs\voices_harm.bin') -Force
$dst = Join-Path $proj 'arm9\source\voices\voice_table.c'
[IO.File]::WriteAllText($dst, $hdr + $t, $u)
# DS 版で追加したデータ (後の時点のスペクトル・非調和性) は別ファイル
$x = [IO.File]::ReadAllText((Join-Path $out 'voice_extra.cpp'), $u)
$x = [regex]::Replace($x, '(?s)const int16_t VOICE_HARM_LATE\[\] = \{.*?\n\};\r?\n', "// VOICE_HARM_LATE は nitrofs/voices_harm.bin に移した`n")
$xhdr = "// voice_extra.c - 音色の追加データ (自動生成。手で編集しない)`n" +
        "//   VOICE_HARM_LATE: 2 つ目の解析窓の倍音 (時間で変わる音色) / VOICE_INHARM: 非調和性 B`n" +
        "//   SoundFont: $Sf2 / 音量の揃え方: $Loudness / 解析のサンプルレート: $Rate Hz`n"
$xdst = Join-Path $proj 'arm9\source\voices\voice_extra.c'
[IO.File]::WriteAllText($xdst, $xhdr + $x, $u)
Write-Host "取り込み完了: $dst" -ForegroundColor Green
Write-Host "取り込み完了: $xdst" -ForegroundColor Green
Write-Host "音量の一覧: $(Join-Path $out 'loudness_report.txt')"
