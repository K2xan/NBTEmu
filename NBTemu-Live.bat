@echo off
rem NBTemu live window: boots the NBT firmware and shows the iDrive screen with controller input
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File "%~dp0runner\live.ps1"
if errorlevel 1 pause
