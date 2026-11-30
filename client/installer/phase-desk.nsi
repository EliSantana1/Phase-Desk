; Phase Desk for Windows: NSIS installer.
;
; Built on any OS with makensis:
;   makensis -DARCH=arm64|x64 -DVERSION=0.1.0 -DSTAGE=<deployed client folder>
;            -DICON=<phasedesk.ico> -DOUTFILE=<setup.exe>
;            -DVCREDIST_VER=<version> -DVCREDIST_URL=<url> -DVCREDIST_SHA512=<sha512> phase-desk.nsi
;
; The VCREDIST values are Moonlight's (wix/MoonlightSetup/Bundle.wxs). As Moonlight's
; setup does, this one installs Microsoft's Visual C++ runtime only where that version
; or a newer one is missing, downloading it from Microsoft and checking its SHA-512.

Unicode true
ManifestDPIAware true
RequestExecutionLevel admin
SetCompressor /SOLID lzma

!ifndef ARCH | VERSION | STAGE | ICON | OUTFILE | VCREDIST_VER | VCREDIST_URL | VCREDIST_SHA512
  !error "Define ARCH, VERSION, STAGE, ICON, OUTFILE and the VCREDIST values"
!endif

!define PRODUCT "Phase Desk"
!define PUBLISHER "Phase Desk developers"
!define EXE "PhaseDesk.exe"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\PhaseDesk"
!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"

!include MUI2.nsh
!include LogicLib.nsh
!include x64.nsh
!include FileFunc.nsh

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
!define MUI_FINISHPAGE_RUN_TEXT "Open ${PRODUCT}"
!define MUI_FINISHPAGE_RUN_FUNCTION OpenApp
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

!define PS `"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NonInteractive -NoProfile -ExecutionPolicy Bypass`

; Files in use can't be replaced: ask the user to close Phase Desk first. An update started
; from inside the app runs silently while the app closes itself: wait up to 30 s for that.
!macro WaitForAppClosedFunction UN
Function ${UN}WaitForAppClosed
  StrCpy $1 0
  retry:
  nsExec::Exec `${PS} -Command "if (Get-Process -Name PhaseDesk -ErrorAction SilentlyContinue) { exit 1 }"`
  Pop $0
  ${If} $0 == 1
    ${If} ${Silent}
    ${AndIf} $1 < 30
      IntOp $1 $1 + 1
      Sleep 1000
      Goto retry
    ${EndIf}
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "Close ${PRODUCT}, then click Retry." /SD IDCANCEL IDRETRY retry
    Abort
  ${EndIf}
FunctionEnd
!macroend
!insertmacro WaitForAppClosedFunction ""
!insertmacro WaitForAppClosedFunction "un."

Function .onInit
  ; One build per processor, so the client decodes with the native graphics driver.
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
  ${DisableX64FSRedirection}
  SetRegView 64
FunctionEnd

Function un.onInit
  ${DisableX64FSRedirection}
  SetRegView 64
FunctionEnd

Function OpenApp
  Exec `"$INSTDIR\${EXE}"`
FunctionEnd

Section "Install"
  SetShellVarContext all
  Call WaitForAppClosed

  DetailPrint "Checking the Microsoft Visual C++ runtime"
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  File "${__FILEDIR__}\vcredist.ps1"
  nsExec::ExecToLog `${PS} -File "$PLUGINSDIR\vcredist.ps1" -Arch ${ARCH} -Version "${VCREDIST_VER}" -Url "${VCREDIST_URL}" -Sha512 "${VCREDIST_SHA512}"`
  Pop $0
  ${If} $0 == 3010
    SetRebootFlag true
  ${ElseIf} $0 != 0
    MessageBox MB_ICONSTOP "${PRODUCT} needs the Microsoft Visual C++ runtime, which could not be installed (error $0). Check the internet connection and run setup again." /SD IDOK
    Abort
  ${EndIf}

  ; Libraries, Qt's plugins and QML modules are replaced as a whole, so none from an older
  ; version (a library renamed by a version change, say) stay behind.
  Delete "$INSTDIR\*.dll"
  RMDir /r "$INSTDIR\plugins"
  RMDir /r "$INSTDIR\qml"

  SetOutPath "$INSTDIR"
  File /r "${STAGE}\*.*"

  CreateShortCut "$SMPROGRAMS\${PRODUCT}.lnk" "$INSTDIR\${EXE}"

  WriteUninstaller "$INSTDIR\uninstall.exe"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayName" "${PRODUCT}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "Publisher" "${PUBLISHER}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\${EXE}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "UninstallString" `"$INSTDIR\uninstall.exe"`
  WriteRegStr HKLM "${UNINSTALL_KEY}" "QuietUninstallString" `"$INSTDIR\uninstall.exe" /S`
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $2 $3 $4
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "EstimatedSize" $2
SectionEnd

Section "Uninstall"
  SetShellVarContext all
  Call un.WaitForAppClosed
  Delete "$SMPROGRAMS\${PRODUCT}.lnk"
  DeleteRegKey HKLM "${UNINSTALL_KEY}"
  ; Only what setup installed; each user's hosts and settings stay with their account.
  !tempfile UNINSTALL_LIST
  !system `python3 "${__FILEDIR__}/list_stage.py" "${STAGE}" "${UNINSTALL_LIST}"` = 0
  !include "${UNINSTALL_LIST}"
  !delfile "${UNINSTALL_LIST}"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
