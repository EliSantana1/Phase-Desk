@echo off
rem Phase Desk Host portable: removes the firewall rule "Allow network access" added.
setlocal
set "exe=%~dp0Phase Desk Host.exe"
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -Command "Start-Process -FilePath $env:ComSpec -ArgumentList '/c', ('\"' + '%~f0' + '\"') -Verb RunAs" >nul 2>&1
  exit /b
)
netsh advfirewall firewall delete rule name="Phase Desk Host (portable)" program="%exe%" >nul 2>&1
echo Done: the firewall rule for Phase Desk Host is removed.
timeout /t 6 >nul
