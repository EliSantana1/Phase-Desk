; Phase Desk Host Compatibility Options for Windows: NSIS installer.
;
; The gaming parts of Phase Desk Host (compatibility-files.txt), kept out of the main
; installer so a computer gets nothing gaming-related by default. Installs into an
; installed Phase Desk Host and turns Compatibility Options on in its settings (choosing
; to install them is the choice); each driver is its own choice, off until the user picks it.
;
; Built on any OS with makensis:
;   makensis -DARCH=arm64|x64 -DVERSION=0.1.0 -DSTAGE=<compatibility part of the stage>
;            -DICON=<phase-desk-host.ico> -DOUTFILE=<setup.exe> -DVIGEMBUS_VERSION=<x.y.z>
;            phase-desk-host-compatibility.nsi
;
; A silent install (/S) picks drivers with /VIGEMBUS=1 and /USBIP=1.

Unicode true
ManifestDPIAware true
RequestExecutionLevel admin
SetCompressor /SOLID lzma

!ifndef ARCH | VERSION | STAGE | ICON | OUTFILE | VIGEMBUS_VERSION
  !error "Define ARCH, VERSION, STAGE, ICON, OUTFILE and VIGEMBUS_VERSION"
!endif

!define HOST "Phase Desk Host"
!define PRODUCT "Phase Desk Host Compatibility Options"
!define PUBLISHER "Phase Desk developers"
!define HOST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\PhaseDeskHost"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\PhaseDeskHostCompatibility"
!define UNINSTALLER "uninstall-compatibility-options.exe"
!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"

!include MUI2.nsh
!include LogicLib.nsh
!include x64.nsh
!include FileFunc.nsh

Name "${PRODUCT}"
OutFile "${OUTFILE}"
BrandingText "${PRODUCT} ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${PRODUCT}"
VIAddVersionKey "CompanyName" "${PUBLISHER}"
VIAddVersionKey "FileDescription" "${PRODUCT} Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "GPL-3.0"

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "This adds the gaming parts of ${HOST}: the game library launcher, game artwork and the DualSense haptics helper, plus the drivers you choose on the next page.$\r$\n$\r$\nThey are meant for personal computers, not work computers."
!insertmacro MUI_PAGE_WELCOME
!define MUI_COMPONENTSPAGE_NODESC
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

!define PS `"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NonInteractive -NoProfile -ExecutionPolicy Bypass`

!macro Run CMD
  DetailPrint `${CMD}`
  nsExec::ExecToLog `${CMD}`
  Pop $0
!macroend

Function .onInit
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

  ; Only into an installed Phase Desk Host.
  ReadRegStr $INSTDIR HKLM "${HOST_KEY}" "InstallLocation"
  ${If} $INSTDIR == ""
  ${OrIfNot} ${FileExists} "$INSTDIR\sunshine.exe"
    MessageBox MB_ICONSTOP "Install ${HOST} first." /SD IDOK
    Abort
  ${EndIf}

  Call SelectSilentDrivers
FunctionEnd

Var SettingChanged   ; 1: Compatibility Options were turned on now, so the host restarts at the end

Function un.onInit
  ${DisableX64FSRedirection}
  SetRegView 64
FunctionEnd

; Files in use (the haptics helper or the launcher) are replaced after the host stops.
!macro StopHelpersFunction UN
Function ${UN}StopHelpers
  !insertmacro Run `${PS} -Command "& { foreach ($$p in @('vibepollo_dualsense_haptics','playnite-launcher')) { Get-Process -Name $$p -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue } }"`
FunctionEnd
!macroend
!insertmacro StopHelpersFunction ""
!insertmacro StopHelpersFunction "un."

Section "Compatibility Options files (required)" SecFiles
  SectionIn RO
  Call StopHelpers
  SetOutPath "$INSTDIR"
  File /r "${STAGE}\*.*"
  !insertmacro Run `"$SYSDIR\icacls.exe" "$INSTDIR\." /reset`

  WriteUninstaller "$INSTDIR\${UNINSTALLER}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayName" "${PRODUCT}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "Publisher" "${PUBLISHER}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\phase-desk-host.ico"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "UninstallString" `"$INSTDIR\${UNINSTALLER}"`
  WriteRegStr HKLM "${UNINSTALL_KEY}" "QuietUninstallString" `"$INSTDIR\${UNINSTALLER}" /S`
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoRepair" 1

  ; Turn Compatibility Options on in the host's settings (read and written as the host reads
  ; them: "pd_compatibility_options = <bool>" in config\sunshine.conf). Exit 10: changed.
  DetailPrint "Turning Compatibility Options on in ${HOST}'s settings"
  nsExec::Exec `${PS} -Command "& { $$f = '$INSTDIR\config\sunshine.conf'; $$lines = @(); if (Test-Path -LiteralPath $$f) { $$lines = @(Get-Content -LiteralPath $$f) }; $$on = $$false; $$found = $$false; $$out = @(foreach ($$l in $$lines) { if ($$l -match '^\s*pd_compatibility_options\s*=\s*(.*?)\s*$$') { $$found = $$true; $$v = $$matches[1]; if (($$v -cin @('true','yes','enable','enabled','on')) -or $$v.Contains('1')) { $$on = $$true; $$l } else { 'pd_compatibility_options = true' } } else { $$l } }); if ($$on) { exit 0 }; if (-not $$found) { $$out += 'pd_compatibility_options = true' }; New-Item -ItemType Directory -Force -Path (Split-Path -LiteralPath $$f) | Out-Null; [IO.File]::WriteAllLines($$f, [string[]]$$out, (New-Object Text.UTF8Encoding $$false)); exit 10 }"`
  Pop $0
  ${If} $0 == 10
    StrCpy $SettingChanged 1
  ${ElseIf} $0 != 0
    MessageBox MB_ICONEXCLAMATION "Compatibility Options could not be turned on in ${HOST}'s settings (error $0). Turn them on there: Settings, Compatibility Options." /SD IDOK
  ${EndIf}
SectionEnd

; ViGEmBus, the virtual game controller driver the host uses, run as the host's web UI
; runs it. It is shared with other programs, so uninstalling leaves it, as upstream does.
Section /o "Virtual game controller driver (ViGEmBus)" SecViGEm
  ; Already installed (this version or newer): nothing to do; running it again would repair it.
  nsExec::Exec `${PS} -Command "& { $$d = Get-PnpDevice -FriendlyName 'Nefarius Virtual Gamepad Emulation Bus' -ErrorAction SilentlyContinue | Select-Object -First 1; if (-not $$d) { exit 1 }; $$v = (Get-PnpDeviceProperty -InputObject $$d -KeyName DEVPKEY_Device_DriverVersion).Data; if ([version]$$v -ge [version]'${VIGEMBUS_VERSION}') { exit 0 } else { exit 1 } }"`
  Pop $0
  ${If} $0 == 0
    DetailPrint "ViGEmBus ${VIGEMBUS_VERSION} or newer is already installed"
    Return
  ${EndIf}
  DetailPrint "Installing ViGEmBus"
  ; /norestart: Windows never restarts by itself; setup says so when a restart is needed.
  ExecWait `"$INSTDIR\scripts\vigembus_installer.exe" /quiet /norestart` $0
  ; 3010: installed, a restart finishes it. 1638: this or a newer version is installed.
  ${If} $0 == 3010
    SetRebootFlag true
  ${ElseIf} $0 != 0
  ${AndIf} $0 != 1638
    MessageBox MB_ICONEXCLAMATION "ViGEmBus did not install (error $0). Game controllers stay unavailable until it is installed." /SD IDOK
  ${EndIf}
SectionEnd

!if /FileExists "${STAGE}\drivers\usbip-win2\install.ps1"
!define HAVE_USBIP
; Microsoft-signed USB/IP transport for DualSense haptics over USB (upstream's step).
Section /o "DualSense haptics driver (USB/IP)" SecUsbIp
  !insertmacro Run `${PS} -File "$INSTDIR\drivers\usbip-win2\install.ps1" -InstallerBestEffort`
SectionEnd
!endif

!if /FileExists "${STAGE}\drivers\vhf-gamepad\install.ps1"
; Virtual gamepad driver (upstream's step).
Section /o "Virtual game controller driver (VHF)" SecGamepad
  !insertmacro Run `${PS} -File "$INSTDIR\drivers\vhf-gamepad\install.ps1" -InstallerBestEffort`
SectionEnd
!endif


; The running host reads its settings when it starts: restart it so they apply now.
Section "-Apply"
  ${If} $SettingChanged == 1
    DetailPrint "Restarting ${HOST}"
    !insertmacro Run `${PS} -Command "& { Get-Service -Name 'PhaseDeskHost' -ErrorAction SilentlyContinue | Where-Object { $$_.Status -eq 'Running' } | Restart-Service -Force }"`
  ${EndIf}
SectionEnd

; Driver choices for a silent install (after the sections, which it refers to).
Function SelectSilentDrivers
  ${GetParameters} $1
  ClearErrors
  ${GetOptions} $1 "/VIGEMBUS=" $2
  ${IfNot} ${Errors}
  ${AndIf} $2 == "1"
    SectionSetFlags ${SecViGEm} ${SF_SELECTED}
  ${EndIf}
  !ifdef HAVE_USBIP
    ClearErrors
    ${GetOptions} $1 "/USBIP=" $2
    ${IfNot} ${Errors}
    ${AndIf} $2 == "1"
      SectionSetFlags ${SecUsbIp} ${SF_SELECTED}
    ${EndIf}
  !endif
FunctionEnd

Section "Uninstall"
  Call un.StopHelpers
  ; Remove the virtual game controller of this or an earlier install, as upstream's
  ; uninstall does (the shared USB/IP transport stays, as upstream leaves it).
  ${If} ${FileExists} "$INSTDIR\drivers\vhf-gamepad\cleanup.ps1"
    !insertmacro Run `${PS} -File "$INSTDIR\drivers\vhf-gamepad\cleanup.ps1" -InstallerBestEffort -RemoveDriverStorePackage 1`
  ${EndIf}
  DeleteRegKey HKLM "${UNINSTALL_KEY}"
  !tempfile UNINSTALL_LIST
  !system `python3 "${__FILEDIR__}/list_stage.py" "${STAGE}" "${UNINSTALL_LIST}"` = 0
  !include "${UNINSTALL_LIST}"
  !delfile "${UNINSTALL_LIST}"
  Delete "$INSTDIR\${UNINSTALLER}"
SectionEnd
