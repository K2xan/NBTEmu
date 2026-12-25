# NBTemu LIVE: boots the NBT firmware in QEMU and shows the HMI screen in a window with iDrive controls.
# Started by NBTemu-Live.bat.  Frames come through a shared raw disk (runner\live\live.disk), controller
# commands go to the guest through QEMU's second serial port on 127.0.0.1:5556.
# Sound: the guest's audio mix comes through the same disk (0x500000) and plays on the default Windows output.
# USB: removable drives (and folders you pick or drop on the window) are hot-plugged into the emulated EHCI
# controller as read-only USB sticks, through QEMU's QMP socket on 127.0.0.1:5557.
param([switch]$Classic, [switch]$Clean)
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
$Live = Join-Path $PSScriptRoot 'live'
New-Item -ItemType Directory -Force -Path $Live | Out-Null
$Disk = Join-Path $Live 'live.disk'
$Ifs  = Join-Path $Live 'nbt_live.ifs'
if (-not (Test-Path $Ifs)) { throw "missing $Ifs (build it with: python3 tools/emu/mklive.py)" }
# fresh live disk every start (zeros): frames, audio, and from 16 MB the 96 MB GL command ring (GPU rendering)
$fs = [IO.File]::Open($Disk, 'Create', 'ReadWrite', 'ReadWrite'); $fs.SetLength(112MB); $fs.Close()

$Qemu = Join-Path $Root 'qemu\qemu-system-x86_64.exe'      # comes with NBTemu; the source folder uses an installed one
if (-not (Test-Path $Qemu)) { $Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe' }
if (-not (Test-Path $Qemu)) { $Qemu = 'qemu-system-x86_64.exe' }
# hard disk: disk\nbt_sda.qcow2 is never written.  What is installed or saved in the head unit goes into disk\mods.qcow2 (only
# the differences) and survives a restart; delete that file = factory state.  -Clean: this start keeps nothing.
$mods = Join-Path $Root 'disk\mods.qcow2'
if (-not $Clean -and -not (Test-Path $mods)) {
  & (Join-Path (Split-Path (Get-Command $Qemu).Source) 'qemu-img.exe') create -q -f qcow2 -F qcow2 -b nbt_sda.qcow2 $mods
}
$hdd = if ($Clean -or -not (Test-Path $mods)) { 'file=disk\nbt_sda.qcow2,if=none,id=d0,format=qcow2,snapshot=on' }
       else { 'file=disk\mods.qcow2,if=none,id=d0,format=qcow2' }
# Two processor cores, unless this PC needed one before (see Wait-Start): delete runner\live\one-core.txt to try two again.
$OneFile = Join-Path $Live 'one-core.txt'; $Ifs1 = Join-Path $Live 'nbt_live1.ifs'; $One = Test-Path $OneFile
# $Soft: QEMU emulates the interrupt controller itself (kernel-irqchip=off) instead of Windows.  Needed on Windows 11 21H2, where QEMU
# stops with "Failed to enable nested virtualization" (see Wait-Start); on Windows 10 QEMU does it by itself.  It cannot start a second core.
$Soft = [Environment]::OSVersion.Version.Build -lt 20348; if ($Soft) { $One = $true }
# The head unit counts its time with the processor's timer: enter this PC's real clocks into the boot image (tools/build/build.py has
# the place).  The timer gets half its real speed: time runs twice as fast while BMW's software starts with its many fixed waiting
# times, then tests/live.sh sets it right (emu-clock).
function Set-Clocks {
  try {
    $w = Add-Type -PassThru -Name Whp -Namespace Nbt -MemberDefinition '[DllImport("WinHvPlatform.dll")] public static extern int WHvGetCapability(uint code, out ulong v, uint size, out uint written);'
    $timer = [uint64]0; $cpu = [uint64]0; $n = [uint32]0
    if ($w::WHvGetCapability(0x1005, [ref]$timer, 8, [ref]$n) -ne 0 -or $timer -lt 1000000 -or $timer -gt 4294967295) { $timer = [uint64]200000000 }
    if ($w::WHvGetCapability(0x1004, [ref]$cpu, 8, [ref]$n) -ne 0 -or $cpu -lt 100000000 -or $cpu -gt 4294967295) { $cpu = [uint64]0 }
    if ($script:Soft) { $timer = [uint64]1000000000 }          # QEMU's own timer runs at 1 GHz
    $b = [IO.File]::ReadAllBytes($Ifs); $ss = [BitConverter]::ToInt32($b, 0x20); $t = [Text.Encoding]::GetEncoding(28591).GetString($b, 0, $ss)
    $i = $t.IndexOf([string]::Join('', [char[]](0xc7, 0x05, 0x70, 0x9b, 0x21, 0x00)), [StringComparison]::Ordinal); if ($i -lt 0 -or $i % 4) { return }
    $sum = [long][BitConverter]::ToUInt32($b, $ss - 4); $new = $false
    foreach ($p in @(($i + 6), [uint64][Math]::Floor($timer / 2)), @(($i + 16), $cpu)) {
      $o = $p[0]; if (-not $p[1] -or [BitConverter]::ToUInt32($b, $o) -eq $p[1]) { continue }
      $v = [BitConverter]::GetBytes([uint32]$p[1]); $new = $true
      for ($k = 0; $k -lt 4; $k++) { $sum += ([long]$b[$o + $k] - $v[$k]) * ([long]1 -shl (8 * (($o + $k) % 4))); $b[$o + $k] = $v[$k] }     # the sum over the start-up program stays 0
    }
    if ($new) { [BitConverter]::GetBytes([uint32]($sum -band 0xffffffffL)).CopyTo($b, $ss - 4); [IO.File]::WriteAllBytes($Ifs, $b) }
  } catch { Write-Host "clocks not set: $_" }
}
# the same boot image for one core: BMW's start-up program gets -P1 instead of -P2 (and its checksum stays right)
function New-OneCoreImage {
  $b = [IO.File]::ReadAllBytes($Ifs); $ss = [BitConverter]::ToInt32($b, 0x20); $t = [Text.Encoding]::GetEncoding(28591).GetString($b, 0, $ss); $i = $t.IndexOf("-P2`0")
  if ($i -lt 0) { throw "no -P2 in $Ifs" }
  $b[$i + 2] = 0x31; $sum = ([long][BitConverter]::ToUInt32($b, $ss - 4) + ([long]1 -shl (8 * (($i + 2) % 4)))) -band 0xffffffffL
  [BitConverter]::GetBytes([uint32]$sum).CopyTo($b, $ss - 4); [IO.File]::WriteAllBytes($Ifs1, $b)
}
# -cpu Penryn: the media engines (io-nme, ...) are Intel-compiler builds that refuse CPUs without GenuineIntel+SSSE3
$qargs = @('-M','pc','-cpu','Penryn','-m','512','-smp','2','-display','none','-no-reboot','-accel','whpx',
  '-kernel','boot\stub.elf','-initrd','runner\live\nbt_live.ifs',   # names inside our folder: its own path may contain spaces
  '-drive',$hdd,
  '-device','ahci,id=ahci','-device','ide-hd,drive=d0,bus=ahci.0',
  '-drive',"file=runner\live\live.disk,if=none,id=lv,format=raw,cache=unsafe",'-device','ide-hd,drive=lv,bus=ahci.1',
  '-serial','file:runner\live\console.log',
  '-serial','tcp:127.0.0.1:5556,server=on,wait=off',
  '-device','usb-ehci,id=ehci',
  # network: USB ethernet (CDC-ECM, the firmware's devnp-ecm.so) on an OHCI controller (usb-net is full speed, EHCI
  # alone has no companion), QEMU user network; Windows 127.0.0.1:2222 -> the HU's sshd (ssh -F runner\ssh\config nbt)
  '-device','pci-ohci,id=ohci,addr=0x8',  # slot 8: IRQ 11 like the EHCI; the default slot gets IRQ 10, which never reaches the guest
  '-netdev','user,id=n0,net=10.0.2.0/24,hostfwd=tcp:127.0.0.1:2222-:2022',
  '-device','usb-net,bus=ohci.0,netdev=n0',
  # the NBT's own UARTs /dev/ser3 + /dev/ser4 (emu-serpl011): ISA 16550s on IRQ 5 / 7 (no printer port: it uses IRQ 7),
  # each a TCP socket the window connects to (Serial tab, runner\live\serial-serN.log).  ISA because PCI interrupts
  # never reach drivers in this guest (pci-serial-4x was tried); QEMU allows four ISA UARTs.
  '-parallel','none',
  '-device','isa-serial,iobase=0x3e8,irq=5,chardev=u3','-chardev','socket,id=u3,host=127.0.0.1,port=5563,server=on,wait=off',
  '-device','isa-serial,iobase=0x2e8,irq=7,chardev=u4','-chardev','socket,id=u4,host=127.0.0.1,port=5564,server=on,wait=off',
  '-qmp','tcp:127.0.0.1:5557,server=on,wait=off',
  '-monitor','none')
$QemuExe = $Qemu
# Windows 11 gives programs without a visible window a coarse clock (64 instead of 1000 ticks a second), at any moment: SSH was four times
# slower on some starts, and with $Soft the head unit's time nearly stood still.  This asks for the exact clock (Windows 10: no effect).
function Set-ExactClock($p) {
  try {
    if (-not $script:Pt) { $script:Pt = Add-Type -PassThru -Name Pt -Namespace Nbt -MemberDefinition '[DllImport("kernel32.dll")] public static extern bool SetProcessInformation(IntPtr p, int c, int[] i, int n);' }
    [void]$script:Pt::SetProcessInformation($p.Handle, 4, [int[]](1, 5, 0), 12)     # ProcessPowerThrottling: neither slow execution nor a coarse clock
  } catch { Write-Host "exact clock: $_" }
}
function Start-HeadUnit {
  $a = $qargs; Set-Clocks
  if ($script:Soft) { $a = $a -replace '^whpx$', 'whpx,kernel-irqchip=off' }
  if ($script:One) { New-OneCoreImage; $a = $a -replace '^2$', '1' -replace 'nbt_live\.ifs$', 'nbt_live1.ifs' }
  $p = Start-Process -FilePath $QemuExe -ArgumentList $a -WorkingDirectory $Root -PassThru -WindowStyle Hidden -RedirectStandardError (Join-Path $Live 'qemu.txt')
  Set-ExactClock $p; $p
}
function Read-Console { try { $f = [IO.File]::Open((Join-Path $Live 'console.log'), 'Open', 'Read', 'ReadWrite'); try { (New-Object IO.StreamReader($f)).ReadToEnd() } finally { $f.Close() } } catch { '' } }
# what both cores are doing, for finding out why a PC gets stuck -> runner\live\stuck.txt
function Save-Stuck {
  try {
    $c = New-Object Net.Sockets.TcpClient('127.0.0.1', 5557); $n = $c.GetStream(); $n.ReadTimeout = 3000; $r = New-Object IO.StreamReader($n); $w = New-Object IO.StreamWriter($n); $w.AutoFlush = $true
    [void]$r.ReadLine(); $w.WriteLine('{"execute":"qmp_capabilities"}'); [void]$r.ReadLine(); $o = @((Get-CimInstance Win32_Processor).Name)
    foreach ($q in 'info registers -a', 'info lapic', 'x /8xw 0x219cc0', 'x /8xb 0x219960', 'xp /16xb 0', 'info registers -a') {
      $w.WriteLine((@{ execute = 'human-monitor-command'; arguments = @{ 'command-line' = $q } } | ConvertTo-Json -Compress))
      do { $l = $r.ReadLine() } while ($l -and $l -notmatch '^\{"(return|error)"'); $j = $l | ConvertFrom-Json; $o += "== $q", $(if ($j.error) { $j.error.desc } else { $j.return })
    }
    $c.Close(); $o | Out-File (Join-Path $Live 'stuck.txt') -Encoding utf8
  } catch { "could not ask QEMU: $_" | Out-File (Join-Path $Live 'stuck.txt') -Encoding utf8 }
}
# On an AMD Ryzen 7 7700 BMW's start-up program got stuck right after "PMM:", where it wakes the second core; with one core it goes on.
function Wait-Start {
  $seen = $null
  while (-not $script:qemu.HasExited) {
    $t = Read-Console
    if ($t.Contains('System page at')) { return }
    if ($t.Contains('PMM:')) { if (-not $seen) { $seen = Get-Date } elseif (((Get-Date) - $seen).TotalSeconds -gt 8) { break } }
    elseif (((Get-Date) - $script:T0).TotalSeconds -gt 40) { return }
    Start-Sleep -Milliseconds 100
  }
  if ($script:qemu.HasExited -and -not $script:Soft -and "$(Get-Content (Join-Path $Live 'qemu.txt') -Raw -ErrorAction SilentlyContinue)" -match 'nested virtualization') {
    Copy-Item (Join-Path $Live 'qemu.txt') (Join-Path $Live 'qemu-first.txt') -Force
    $script:Soft = $script:One = $true; $script:T0 = Get-Date; $script:qemu = Start-HeadUnit; Wait-Start; return
  }
  if ($script:qemu.HasExited -or $script:One) { return }
  Save-Stuck; Copy-Item (Join-Path $Live 'console.log') (Join-Path $Live 'console-stuck.log') -Force
  Stop-Process -Id $script:qemu.Id -Force; $script:qemu.WaitForExit(); $script:One = $true
  $script:qemu = Start-HeadUnit; Wait-Start
  if ((Read-Console).Contains('System page at')) { 'This PC gets stuck with two processor cores, so the head unit starts with one. Delete this file to try two again.' | Out-File $OneFile -Encoding utf8 }
}
Remove-Item (Join-Path $Live 'console.log') -ErrorAction SilentlyContinue      # the old one says nothing about this start
# if anything below fails: stop what was started, or NBTemu.exe waits for it and never shows the error
trap { foreach ($x in $kombi, $qemu) { if ($x -and -not $x.HasExited) { Stop-Process -Id $x.Id -Force -ErrorAction SilentlyContinue } }; break }
$T0 = Get-Date; $qemu = Start-HeadUnit

# Windows' ssh.exe refuses the login key when other users of this PC may read it, as in a folder like C:\NBTemu: only this user, SYSTEM and Administrators
$key = Join-Path $PSScriptRoot 'ssh\nbtemu_rsa'
if (Test-Path $key) { & "$env:SystemRoot\System32\icacls.exe" $key /inheritance:r /grant:r "*$([Security.Principal.WindowsIdentity]::GetCurrent().User.Value):F" '*S-1-5-18:F' '*S-1-5-32-544:F' /remove:g '*S-1-5-32-545' '*S-1-5-11' '*S-1-1-0' | Out-Null }

# BMW's instrument cluster + head-up display software (kombi\), shown in the window's cluster card
$kombi = & (Join-Path $Root 'kombi\start.ps1')
foreach ($x in $kombi, (Get-Process -Id $PID)) { if ($x) { Set-ExactClock $x } }

# Window: the WebView2 interface (NbtHost.cs + runner\ui) when the WebView2 SDK DLLs are in runner\webview2,
# else (or with -Classic) the old WinForms viewer (NbtLive.cs).  Both share NbtUsb.cs (USB sticks, sound, AUX).
$wv2 = Join-Path $PSScriptRoot 'webview2'
$useWeb = (-not $Classic) -and (Test-Path (Join-Path $wv2 'Microsoft.Web.WebView2.WinForms.dll'))
if ($useWeb) {
  $core = Join-Path $wv2 'Microsoft.Web.WebView2.Core.dll'; $wf = Join-Path $wv2 'Microsoft.Web.WebView2.WinForms.dll'
  Add-Type -Path $core, $wf
  Add-Type -Path (Join-Path $PSScriptRoot 'NbtHost.cs'), (Join-Path $PSScriptRoot 'NbtReport.cs'), (Join-Path $PSScriptRoot 'NbtUsb.cs') `
           -ReferencedAssemblies System.Windows.Forms, System.Drawing, System.Web.Extensions, System.IO.Compression, $core, $wf
} else {
  Add-Type -Path (Join-Path $PSScriptRoot 'NbtLive.cs'), (Join-Path $PSScriptRoot 'NbtUsb.cs') -ReferencedAssemblies System.Windows.Forms, System.Drawing
}
Wait-Start
[System.Windows.Forms.Application]::EnableVisualStyles()
if ($useWeb) { $form = New-Object NbtHost($Disk, $qemu, 5557, $Root) } else { $form = New-Object NbtLive($Disk, $qemu, 5557) }
[System.Windows.Forms.Application]::Run($form)
if ($kombi -and -not $kombi.HasExited) { Stop-Process -Id $kombi.Id -Force -ErrorAction SilentlyContinue }
if (-not $qemu.HasExited) { Stop-Process -Id $qemu.Id -Force -ErrorAction SilentlyContinue }
