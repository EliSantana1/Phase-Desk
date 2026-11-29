; Phase Desk Host for Windows: NSIS installer.
;
; Built on any OS with makensis:
;   makensis -DARCH=arm64|x64 -DVERSION=0.1.0 -DSTAGE=<main part of the stage>
;            -DCOMPAT_STAGE=<Compatibility Options part> -DICON=<phase-desk-host.ico>
;            -DOUTFILE=<setup.exe> phase-desk-host.nsi
; (split_stage.py splits the cmake --install prefix into the two parts.)
;
; The gaming parts (compatibility-files.txt) are not in it: they are the separate
; Compatibility Options package (phase-desk-host-compatibility.nsi).
;
; It runs the host's own scripts in the order upstream's WiX installer runs them:
; stop the service and its processes, copy the files, reset the folder permissions,
; migrate an older configuration, add the host to PATH, install and start the service,
; and allow it through the firewall. Uninstalling undoes each step and asks before
; it deletes the settings.

Unicode true
ManifestDPIAware true
RequestExecutionLevel admin
SetCompressor /SOLID lzma

!ifndef ARCH | VERSION | STAGE | COMPAT_STAGE | ICON | OUTFILE
  !error "Define ARCH, VERSION, STAGE, COMPAT_STAGE, ICON and OUTFILE"
!endif

!define PRODUCT "Phase Desk Host"
!define PUBLISHER "Phase Desk developers"
!define SERVICE "PhaseDeskHost"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\PhaseDeskHost"
!define COMPAT_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\PhaseDeskHostCompatibility"
!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"

!include MUI2.nsh
!include LogicLib.nsh
!include x64.nsh
!include FileFunc.nsh

!if /FileExists "${STAGE}\drivers\sudovda\install.ps1"
  !define HAVE_SUDOVDA
!endif
!if /FileExists "${STAGE}\drivers\sunshine\install.ps1"
  !define HAVE_VDD
!endif

Name "${PRODUCT}"
OutFile "${OUTFILE}"
InstallDir "$PROGRAMFILES64\${PRODUCT}"
InstallDirRegKey HKLM "${UNINSTALL_KEY}" "InstallLocation"
BrandingText "${PRODUCT} ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${PRODUCT}"
VIAddVersionKey "CompanyName" "${PUBLISHER}"
VIAddVersionKey "FileDescription" "${PRODUCT} Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "GPL-3.0"

!define MUI_ABORTWARNING
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Open ${PRODUCT} Settings"
!define MUI_FINISHPAGE_RUN_FUNCTION OpenSettings
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

; ---------------------------------------------------------------------------
; Shared steps

; Run a command line, logging its output to the details list.
!macro Run CMD
  DetailPrint `${CMD}`
  nsExec::ExecToLog `${CMD}`
  Pop $0
!macroend

!define PS `"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NonInteractive -NoProfile -ExecutionPolicy Bypass`

!macro StopHostFunction UN
Function ${UN}StopHost
  DetailPrint "Stopping ${PRODUCT}"
  ; The services of this and earlier installs, then any process they left running.
  !insertmacro Run `${PS} -Command "& { foreach ($$name in @('${SERVICE}','ApolloService','SunshineService','VibeshineService','sunshinesvc')) { $$svc = Get-Service -Name $$name -ErrorAction SilentlyContinue; if ($$svc -and $$svc.Status -ne 'Stopped') { Stop-Service -Name $$name -Force -ErrorAction SilentlyContinue; try { $$svc.WaitForStatus('Stopped','00:00:30') } catch {} } } }"`
  !insertmacro Run `${PS} -Command "& { foreach ($$p in @('sunshine','sunshinesvc','sunshine_wgc_capture','sunshine_display_helper','sunshine_end_stream_hotkey','playnite-launcher','playnite_launcher','apollo','apollosvc','vibepollo_dualsense_haptics')) { Get-Process -Name $$p -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue } }"`
FunctionEnd
!macroend
!insertmacro StopHostFunction ""
!insertmacro StopHostFunction "un."

Function .onInit
  ; One build per processor: an x64 host on ARM64 would run emulated and could not
  ; drive the hardware encoder.
  !if "${ARCH}" == "arm64"
    ${IfNot} ${IsNativeARM64}
      MessageBox MB_ICONSTOP "This is ${PRODUCT} for ARM64 Windows. Use the x64 version on this computer." /SD IDOK
      Abort
    ${EndIf}
  !else if "${ARCH}" == "x64"
    ${IfNot} ${IsNativeAMD64}
      MessageBox MB_ICONSTOP "This is ${PRODUCT} for x64 Windows. Use the ARM64 version on this computer." /SD IDOK
      Abort
    ${EndIf}
  !else
    !error "ARCH must be arm64 or x64"
  !endif
  ; The installer is a 32-bit program: use the native System32 and registry.
  ${DisableX64FSRedirection}
  SetRegView 64
FunctionEnd

Function un.onInit
  ${DisableX64FSRedirection}
  SetRegView 64
FunctionEnd

Function OpenSettings
  ; As the user who ran setup: the shortcut opens the settings page in their browser.
  Exec `"$INSTDIR\sunshine.exe" --shortcut`
FunctionEnd

; ---------------------------------------------------------------------------
; Install

Section "Install"
  SetShellVarContext all
  ; A new install (no configuration yet) migrates older settings, as upstream does.
  StrCpy $1 "new"
  ${If} ${FileExists} "$INSTDIR\config\*.*"
    StrCpy $1 "update"
  ${EndIf}

  Call StopHost

  ; Without Compatibility Options, no gaming parts stay from an earlier install.
  ReadRegStr $2 HKLM "${COMPAT_KEY}" "InstallLocation"
  ${If} $2 == ""
    !tempfile COMPAT_LIST
    !system `python3 "${__FILEDIR__}/list_stage.py" "${COMPAT_STAGE}" "${COMPAT_LIST}"` = 0
    !include "${COMPAT_LIST}"
    !delfile "${COMPAT_LIST}"
  ${EndIf}

  SetOutPath "$INSTDIR"
  File /r "${STAGE}\*.*"
  File "/oname=phase-desk-host.ico" "${ICON}"

  !insertmacro Run `"$SYSDIR\icacls.exe" "$INSTDIR\." /reset`

  ; Virtual display drivers (x64), as upstream's installer installs them.
  !ifdef HAVE_SUDOVDA
    WriteRegDWORD HKLM "SOFTWARE\SudoMaker\SudoVDA" "sdrBits" 10
    WriteRegDWORD HKLM "SOFTWARE\SudoMaker\SudoVDA" "hdrBits" 12
    !insertmacro Run `${PS} -File "$INSTDIR\drivers\sudovda\install.ps1" -InstallerBestEffort`
  !endif
  !ifdef HAVE_VDD
    !insertmacro Run `${PS} -File "$INSTDIR\drivers\sunshine\install.ps1" -InstallerBestEffort -DailyUnsignedPolicy 0`
    !insertmacro Run `${PS} -File "$INSTDIR\drivers\sunshine\install.ps1" -RegisterVulkanLayerOnly`
  !endif

  ${If} $1 == "new"
    !insertmacro Run `"$SYSDIR\cmd.exe" /C ""$INSTDIR\scripts\migrate-config.bat""`
    !insertmacro Run `${PS} -File "$INSTDIR\scripts\installer-migrations.ps1"`
  ${EndIf}
  !insertmacro Run `"$SYSDIR\cmd.exe" /C ""$INSTDIR\scripts\update-path.bat" add"`

  ; The service starts with Windows, like upstream's. An update keeps the start type
  ; the user chose: uninstall-service.bat saves it and install-service.bat restores it.
  !insertmacro Run `"$SYSDIR\cmd.exe" /C ""$INSTDIR\scripts\uninstall-service.bat""`
  !insertmacro Run `"$SYSDIR\cmd.exe" /C ""$INSTDIR\scripts\install-service.bat""`
  !insertmacro Run `"$SYSDIR\cmd.exe" /C ""$INSTDIR\scripts\add-firewall-rule.bat""`

  CreateShortCut "$SMPROGRAMS\${PRODUCT}.lnk" "$INSTDIR\sunshine.exe" "--shortcut" "$INSTDIR\phase-desk-host.ico" 0 SW_SHOWNORMAL "" "Open ${PRODUCT} Settings"

  WriteUninstaller "$INSTDIR\uninstall.exe"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayName" "${PRODUCT}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "Publisher" "${PUBLISHER}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\phase-desk-host.ico"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "UninstallString" `"$INSTDIR\uninstall.exe"`
  WriteRegStr HKLM "${UNINSTALL_KEY}" "QuietUninstallString" `"$INSTDIR\uninstall.exe" /S`
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $2 $3 $4
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "EstimatedSize" $2
SectionEnd

; ---------------------------------------------------------------------------
; Uninstall

Section "Uninstall"
  SetShellVarContext all
  Call un.StopHost

  ; Compatibility Options go with the host (their own uninstall removes their drivers).
  ReadRegStr $2 HKLM "${COMPAT_KEY}" "InstallLocation"
  ${If} $2 != ""
  ${AndIf} ${FileExists} "$INSTDIR\uninstall-compatibility-options.exe"
    DetailPrint "Removing Compatibility Options"
    ExecWait `"$INSTDIR\uninstall-compatibility-options.exe" /S _?=$INSTDIR`
  ${EndIf}
  DeleteRegKey HKLM "${COMPAT_KEY}"
  ; The uninstaller can stay locked for a moment after it ends.
  StrCpy $3 0
  ${DoWhile} ${FileExists} "$INSTDIR\uninstall-compatibility-options.exe"
    ${IfThen} $3 >= 20 ${|} ${ExitDo} ${|}
    Delete "$INSTDIR\uninstall-compatibility-options.exe"
    ${IfThen} ${FileExists} "$INSTDIR\uninstall-compatibility-options.exe" ${|} Sleep 250 ${|}
    IntOp $3 $3 + 1
  ${Loop}

  ; Put back NVIDIA driver settings the host changed, before its files go.
  ${If} ${FileExists} "$INSTDIR\sunshine.exe"
    !insertmacro Run `"$INSTDIR\sunshine.exe" --restore-nvprefs-undo`
  ${EndIf}

  ; Virtual display drivers: like upstream, they stay unless the user removes them
  ; (silent uninstall: /REMOVEDRIVERS=1).
  !ifdef HAVE_VDD
    !insertmacro Run `${PS} -File "$INSTDIR\drivers\sunshine\install.ps1" -UnregisterVulkanLayerOnly`
  !endif
  !ifdef HAVE_SUDOVDA | HAVE_VDD
    StrCpy $4 "0"
    ${GetParameters} $5
    ClearErrors
    ${GetOptions} $5 "/REMOVEDRIVERS=" $6
    ${IfNot} ${Errors}
      StrCpy $4 $6
    ${ElseIfNot} ${Silent}
      MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 "Also remove the virtual display drivers?" IDNO +2
      StrCpy $4 "1"
    ${EndIf}
    ${If} $4 == "1"
      !ifdef HAVE_SUDOVDA
        !insertmacro Run `${PS} -File "$INSTDIR\drivers\sudovda\install.ps1" -Uninstall`
      !endif
      !ifdef HAVE_VDD
        !insertmacro Run `${PS} -File "$INSTDIR\drivers\sunshine\install.ps1" -Uninstall`
      !endif
    ${EndIf}
  !endif
  !ifdef HAVE_SUDOVDA
    DeleteRegValue HKLM "SOFTWARE\SudoMaker\SudoVDA" "sdrBits"
    DeleteRegValue HKLM "SOFTWARE\SudoMaker\SudoVDA" "hdrBits"
    DeleteRegKey /ifempty HKLM "SOFTWARE\SudoMaker\SudoVDA"
    DeleteRegKey /ifempty HKLM "SOFTWARE\SudoMaker"
  !endif
  !insertmacro Run `"$SYSDIR\cmd.exe" /C ""$INSTDIR\scripts\uninstall-service.bat""`
  !insertmacro Run `"$SYSDIR\cmd.exe" /C ""$INSTDIR\scripts\delete-firewall-rule.bat""`
  !insertmacro Run `"$SYSDIR\cmd.exe" /C ""$INSTDIR\scripts\update-path.bat" remove"`

  Delete "$SMPROGRAMS\${PRODUCT}.lnk"
  DeleteRegKey HKLM "${UNINSTALL_KEY}"

  ; Settings, paired devices and logs (in config) stay unless the user removes them.
  ${If} ${FileExists} "$INSTDIR\config\*.*"
    MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 "Also delete the ${PRODUCT} settings and paired devices?" /SD IDNO IDYES deleteAll
  ${EndIf}
  ; Everything this installer put there, listed when the installer was built.
  !tempfile UNINSTALL_LIST
  !system `python3 "${__FILEDIR__}/list_stage.py" "${STAGE}" "${UNINSTALL_LIST}"` = 0
  !include "${UNINSTALL_LIST}"
  !delfile "${UNINSTALL_LIST}"
  Delete "$INSTDIR\phase-desk-host.ico"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
  Goto done
deleteAll:
  RMDir /r "$INSTDIR"
done:
SectionEnd
