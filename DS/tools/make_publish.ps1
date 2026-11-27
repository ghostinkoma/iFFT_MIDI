# GitHub (ghostinkoma/iFFT_MIDI の DS フォルダ) に上げるファイル一式を作る
#   .\tools\make_publish.ps1                      … D:\hobby\DS\publish\DS に作る
#   .\tools\make_publish.ps1 -Out C:\work\DS      … 別の場所に作る
# 入れるもの: ソース・Makefile・ビルド/起動スクリプト・音色データ・ツール・説明書
# 入れないもの: MIDI 曲・録音 (WAV)・ROM (*.nds)・ビルドの生成物・安定版の控え (stable)・比較用 ROM (compare)
#   ただし配布用の ROM (release\ の中。tools\make_release.ps1 が作る) はそのまま release\ に入れる
# 説明書は英語と日本語の両方 (上流リポジトリと同じく README.md = 英語、README_JP.md = 日本語):
#   docs\README_github_EN.md → README.md        docs\README_github_JP.md → README_JP.md
#   docs\LICENSE_DS_EN.md    → LICENSE.md       docs\LICENSE_DS_JP.md    → LICENSE_JP.md
#   README.md (このプロジェクトの開発記録) → docs\開発記録.md (先頭に英語版へのリンクを足す)。英語版は docs\DevLog.md
#   ほかの docs\*.md (バグ修正履歴・検討メモと、それぞれの英語版) はそのまま docs\ へ

param([string]$Out = 'D:\hobby\DS\publish\DS')

$ErrorActionPreference = 'Stop'
$proj = Split-Path $PSScriptRoot -Parent

if (Test-Path $Out) { Remove-Item $Out -Recurse -Force }
New-Item -ItemType Directory -Force $Out, "$Out\docs", "$Out\arm9", "$Out\arm7", "$Out\tools\gm_extract", "$Out\tools\timing_test" | Out-Null

Copy-Item "$proj\arm9\source" "$Out\arm9\" -Recurse
Copy-Item "$proj\arm7\source" "$Out\arm7\" -Recurse
Copy-Item "$proj\common" $Out -Recurse
New-Item -ItemType Directory -Force "$Out\nitrofs" | Out-Null
Copy-Item "$proj\nitrofs\SongList.txt", "$proj\nitrofs\voices_harm.bin" "$Out\nitrofs\"
Copy-Item "$proj\Makefile", "$proj\Makefile.arm9", "$proj\Makefile.arm7", "$proj\build.ps1", "$proj\run.ps1", "$proj\.gitignore" $Out
Copy-Item "$proj\tools\make_publish.ps1", "$proj\tools\make_release.ps1" "$Out\tools\"
Copy-Item "$proj\tools\gm_extract\src" "$Out\tools\gm_extract\" -Recurse
Copy-Item "$proj\tools\gm_extract\make_voices.ps1", "$proj\tools\gm_extract\build_tool.ps1" "$Out\tools\gm_extract\"
Copy-Item "$proj\tools\timing_test\*" "$Out\tools\timing_test\"

Copy-Item "$proj\docs\README_github_EN.md" "$Out\README.md"
Copy-Item "$proj\docs\README_github_JP.md" "$Out\README_JP.md"
Copy-Item "$proj\docs\LICENSE_DS_EN.md" "$Out\LICENSE.md"
Copy-Item "$proj\docs\LICENSE_DS_JP.md" "$Out\LICENSE_JP.md"
$u8 = New-Object Text.UTF8Encoding($false)
$log = [IO.File]::ReadAllText("$proj\README.md", $u8)
$log = $log -replace '^# iFFT MIDI DS\r?\n', "# iFFT MIDI DS — 開発記録`n`n[English](DevLog.md) | 日本語`n"
$log = $log.Replace('`docs/検討_音質_ステレオ_外部読み込み.md`', '[検討_音質_ステレオ_外部読み込み.md](検討_音質_ステレオ_外部読み込み.md)')
[IO.File]::WriteAllText("$Out\docs\開発記録.md", $log, $u8)
$skip = 'README_github_EN.md', 'README_github_JP.md', 'LICENSE_DS_EN.md', 'LICENSE_DS_JP.md'
Get-ChildItem "$proj\docs" -Filter *.md | Where-Object { $_.Name -notin $skip } | Copy-Item -Destination "$Out\docs\"

# 配布用の ROM と説明 (release\)
if (Test-Path "$proj\release") { Copy-Item "$proj\release" $Out -Recurse }

# 曲・録音・ROM・生成物が紛れ込んでいないか (release\ の ROM だけは配布用なので通す)
$relDir = Join-Path $Out 'release'
$bad = Get-ChildItem $Out -Recurse -File | Where-Object {
    $_.Extension -in '.mid', '.smf', '.midi', '.wav', '.nds', '.elf', '.exe', '.obj', '.dms' -and
    -not ($_.Extension -eq '.nds' -and $_.DirectoryName -eq $relDir)
}
if ($bad) { $bad.FullName; Write-Error '公開してはいけないファイルが入っています' }

$files = Get-ChildItem $Out -Recurse -File
Write-Host ("作成: {0}  ({1} ファイル, {2:N1} MB)" -f $Out, $files.Count, (($files | Measure-Object Length -Sum).Sum / 1MB)) -ForegroundColor Green
