@echo off
setlocal enabledelayedexpansion

rem Get the Phase Desk Host root directory
for %%I in ("%~dp0\..") do set "ROOT_DIR=%%~fI"

set SERVICE_NAME=PhaseDeskHost
set "SERVICE_BIN=%ROOT_DIR%\tools\sunshinesvc.exe"
set "SERVICE_CONFIG_DIR=%LOCALAPPDATA%\Phase Desk Host"
set "LEGACY_SERVICE_CONFIG_FILE=%LOCALAPPDATA%\SudoMaker\Apollo\service_start_type.txt"
set "SERVICE_CONFIG_FILE=%SERVICE_CONFIG_DIR%\service_start_type.txt"

rem Phase Desk Host: the service starts with Windows, as upstream's installer sets it, unless
rem the user chose another start type before an update (saved by uninstall-service.bat).
set SERVICE_START_TYPE=auto

rem Remove the services of earlier installs, keeping the start type the user chose
if not exist "%SERVICE_CONFIG_FILE%" if exist "%LEGACY_SERVICE_CONFIG_FILE%" (
    if not exist "%SERVICE_CONFIG_DIR%\" mkdir "%SERVICE_CONFIG_DIR%\"
    move /y "%LEGACY_SERVICE_CONFIG_FILE%" "%SERVICE_CONFIG_FILE%" >nul
)
net stop sunshinesvc
sc delete sunshinesvc
net stop ApolloService
sc delete ApolloService

rem Check if the service already exists
sc qc %SERVICE_NAME% > nul 2>&1
if %ERRORLEVEL%==0 (
    rem Stop the existing service if running
    net stop %SERVICE_NAME%

    rem Reconfigure the existing service
    set SC_CMD=config
) else (
    rem Create a new service
    set SC_CMD=create
)

rem Check if we have a saved start type from previous installation
if exist "%SERVICE_CONFIG_FILE%" (
    rem Debug output file content
    type "%SERVICE_CONFIG_FILE%"

    rem Read the saved start type
    for /f "usebackq delims=" %%a in ("%SERVICE_CONFIG_FILE%") do (
        set "SAVED_START_TYPE=%%a"
    )

    echo Raw saved start type: [!SAVED_START_TYPE!]

    rem Check start type
    if "!SAVED_START_TYPE!"=="2-delayed" (
        set SERVICE_START_TYPE=delayed-auto
    ) else if "!SAVED_START_TYPE!"=="2" (
        set SERVICE_START_TYPE=auto
    ) else if "!SAVED_START_TYPE!"=="3" (
        set SERVICE_START_TYPE=demand
    ) else if "!SAVED_START_TYPE!"=="4" (
        set SERVICE_START_TYPE=disabled
    )

    del "%SERVICE_CONFIG_FILE%"
)

echo Setting service start type set to: [!SERVICE_START_TYPE!]

rem Run the sc command to create/reconfigure the service
sc %SC_CMD% %SERVICE_NAME% binPath= "\"%SERVICE_BIN%\"" start= %SERVICE_START_TYPE% DisplayName= "Phase Desk Host"

rem Set the description of the service
sc description %SERVICE_NAME% "Shares this computer's screen with Phase Desk clients."

rem Start the new service
net start %SERVICE_NAME%
