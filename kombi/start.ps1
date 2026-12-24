# Starts the instrument cluster + HUD (kombi-emu.exe) on http://127.0.0.1:5570/ and returns the process.  Needs kombi\data (the
# unpacked cluster software from the user's own psdzdata).  -Show opens the stand-alone page in the default browser.
param([int]$Port = 5570, [switch]$Show)
$d = Join-Path $PSScriptRoot 'data'; $exe = Join-Path $PSScriptRoot 'kombi-emu.exe'
if (-not (Test-Path $exe) -or -not (Test-Path (Join-Path $d 'syms.txt'))) { return }
$ui = Join-Path (Split-Path -Parent $PSScriptRoot) 'runner\ui'
$a = "-s syms.txt -S ..\start.sig -L $Port -w `"$ui`" bc000000=swfl_000016e8_bc000000.img bec00000=swfl_000016e7_bec00000.img bf400000=swfl_000016e6_bf400000.img"
$p = Start-Process $exe -ArgumentList $a -WorkingDirectory $d -WindowStyle Hidden -PassThru -RedirectStandardError (Join-Path $d 'kombi.log')
if ($Show) { Start-Process "http://127.0.0.1:$Port/" }
$p
