@echo off

rem Get the Phase Desk Host root directory
for %%I in ("%~dp0\..") do set "ROOT_DIR=%%~fI"

set RULE_NAME="Phase Desk Host"
set PROGRAM_BIN="%ROOT_DIR%\sunshine.exe"

rem Replace the rules of earlier installs instead of adding duplicates
netsh advfirewall firewall delete rule name=Apollo >nul 2>&1
netsh advfirewall firewall delete rule name=%RULE_NAME% >nul 2>&1

rem Add the rule
netsh advfirewall firewall add rule name=%RULE_NAME% dir=in action=allow protocol=tcp program=%PROGRAM_BIN% enable=yes
netsh advfirewall firewall add rule name=%RULE_NAME% dir=in action=allow protocol=udp program=%PROGRAM_BIN% enable=yes
