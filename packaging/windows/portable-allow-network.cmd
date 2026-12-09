@echo off
rem Phase Desk Host portable: let other computers reach it through Windows Firewall.
rem Adds one firewall rule for "Phase Desk Host.exe" in this folder (needs an administrator once).
setlocal
set "exe=%~dp0Phase Desk Host.exe"
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -Command "Start-Process -FilePath $env:ComSpec -ArgumentList '/c', ('\"' + '%~f0' + '\"') -Verb RunAs" >nul 2>&1
  exit /b
)
netsh advfirewall firewall delete rule name="Phase Desk Host (portable)" program="%exe%" >nul 2>&1
netsh advfirewall firewall add rule name="Phase Desk Host (portable)" dir=in action=allow program="%exe%" enable=yes >nul
if errorlevel 1 (
  echo Phase Desk Host could not be allowed through Windows Firewall.
) else (
  echo Done: other computers on this network can now reach Phase Desk Host.
  echo To undo it, open "Remove network access" in this folder.
)
timeout /t 6 >nul
