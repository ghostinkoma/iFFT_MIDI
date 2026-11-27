# 録音用の ROM を一時的に作って melonDS で起動し、SD (DLDI フォルダ同期) に書かれた capture.wav を取り出す
#   -Song: 最初に再生する曲の番号  -Seconds: 録音する秒数  -Out: 保存先  -SdDir: melonDS の DLDI フォルダ (SD のルート)
param([int]$Song, [int]$Seconds = 8, [string]$Out, [string[]]$Extra = @(), [string]$SdDir = 'D:\hobby\midi\mididata')
$p = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$u = New-Object Text.UTF8Encoding($false)
$f = "$p\arm9\source\main.c"
$orig = [IO.File]::ReadAllText($f, $u)
$pre = "#define START_DEBUG`n#define START_SONG $Song`n#define START_CAPTURE $Seconds`n"
foreach ($e in $Extra) { if ($e) { $pre += "#define $e`n" } }
[IO.File]::WriteAllText($f, $pre + $orig, $u)
try { & "$p\build.ps1" | Out-Null } finally { [IO.File]::WriteAllText($f, $orig, $u) }
Get-Process melonDS -ErrorAction SilentlyContinue | Stop-Process
Start-Sleep 1
Remove-Item (Join-Path $SdDir 'capture.wav') -ErrorAction SilentlyContinue
& "$p\run.ps1"
Start-Sleep ($Seconds + 12)
$pr = Get-Process melonDS
$pr.CloseMainWindow() | Out-Null
if (-not $pr.WaitForExit(15000)) { $pr | Stop-Process; 'killed' }
Start-Sleep 1
if (Test-Path (Join-Path $SdDir 'capture.wav')) { Move-Item (Join-Path $SdDir 'capture.wav') $Out -Force; "saved $Out $((Get-Item $Out).Length)" } else { 'no capture' }

