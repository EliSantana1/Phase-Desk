@echo off

set RULE_NAME="Phase Desk Host"

rem Delete the rule
netsh advfirewall firewall delete rule name=%RULE_NAME%
netsh advfirewall firewall delete rule name=Apollo >nul 2>&1
