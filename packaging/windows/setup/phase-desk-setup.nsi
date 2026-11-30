; Phase Desk Setup: one installer for Windows x64 and ARM64. It installs Phase Desk (the app
; you connect from), Phase Desk Host (so other computers can connect to this one) and, on
; personal computers, the Compatibility Options. It holds each part's own installer for both
; processors and runs the chosen ones for this computer's processor; each part keeps its own
; entry in Windows' installed apps.
;
; Updates from inside the apps run it silently:
;   /S /UPDATE=client   Phase Desk (if installed), which opens again afterwards
;   /S /UPDATE=host     Phase Desk Host and its Compatibility Options (if installed)
;
; makensis -DVERSION=<version> -DICON=<phasedesk.ico> -DOUTFILE=<setup.exe>
;          -DCLIENT_X64=<file> -DCLIENT_ARM64=<file> -DHOST_X64=<file> -DHOST_ARM64=<file>
;          -DCOMPAT_X64=<file> -DCOMPAT_ARM64=<file> phase-desk-setup.nsi

Unicode true
ManifestDPIAware true
RequestExecutionLevel admin
; The parts are installers, compressed already.
SetCompress off

!ifndef VERSION | ICON | OUTFILE | CLIENT_X64 | CLIENT_ARM64 | HOST_X64 | HOST_ARM64 | COMPAT_X64 | COMPAT_ARM64
  !error "Define VERSION, ICON, OUTFILE and the six part installers"
!endif

!define PRODUCT "Phase Desk"
!define PUBLISHER "Phase Desk developers"
!define CLIENT_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\PhaseDesk"
!define HOST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\PhaseDeskHost"
!define COMPAT_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\PhaseDeskHostCompatibility"
!define MUI_ICON "${ICON}"

!include MUI2.nsh
!include LogicLib.nsh
!include x64.nsh
!include FileFunc.nsh
!include Sections.nsh
!include nsDialogs.nsh

Name "${PRODUCT}"
OutFile "${OUTFILE}"
BrandingText "${PRODUCT} ${VERSION}"
ShowInstDetails show

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${PRODUCT}"
VIAddVersionKey "CompanyName" "${PUBLISHER}"
VIAddVersionKey "FileDescription" "${PRODUCT} Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "GPL-3.0"

Var Arch      ; x64 or arm64
Var Update    ; "", client or host (/UPDATE=)
Var Failed    ; the parts that didn't install, for the message at the end

!define PS `"$SYSDIR\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NonInteractive -NoProfile -ExecutionPolicy Bypass`

!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "Phase Desk ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "Fast remote desktop for Windows and Linux.$\r$\n$\r$\nOn the next page, choose what this computer needs:$\r$\n$\r$\n•  Phase Desk, to connect to your other computers.$\r$\n•  Phase Desk Host, so your other computers can connect to this one.$\r$\n$\r$\nClick Next to continue."
!insertmacro MUI_PAGE_WELCOME
!define MUI_COMPONENTSPAGE_SMALLDESC
!define MUI_COMPONENTSPAGE_TEXT_TOP "Choose what to install on this computer. You can run Phase Desk Setup again later to add the other part."
!define MUI_PAGE_CUSTOMFUNCTION_LEAVE ComponentsLeave
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "Open Phase Desk"
!define MUI_FINISHPAGE_RUN_FUNCTION OpenClient
!define MUI_FINISHPAGE_SHOWREADME ""
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Open Phase Desk Host Settings"
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION OpenHostSettings
!define MUI_PAGE_CUSTOMFUNCTION_SHOW FinishShow
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_LANGUAGE "English"

; Runs one part's installer for this computer's processor; $0 is its exit code (0: installed).
; Each part has its own file: a finished installer can stay locked for a moment (Windows still
; closing or scanning it), so a shared name could not be written by the next part.
!macro RunPart NAME X64 ARM64 ARGS
  InitPluginsDir
  SetOutPath "$PLUGINSDIR"
  ${If} $Arch == "arm64"
    File "/oname=${NAME}.exe" "${ARM64}"
  ${Else}
    File "/oname=${NAME}.exe" "${X64}"
  ${EndIf}
  ExecWait `"$PLUGINSDIR\${NAME}.exe" ${ARGS}` $0
  ; Removed as soon as it is unlocked (up to 5 seconds); Setup's temporary folder goes at the end.
  StrCpy $1 0
  ${Do}
    Delete "$PLUGINSDIR\${NAME}.exe"
    ${IfNot} ${FileExists} "$PLUGINSDIR\${NAME}.exe"
      ${ExitDo}
    ${EndIf}
    IntOp $1 $1 + 1
    ${If} $1 >= 20
      ${ExitDo}
    ${EndIf}
    Sleep 250
  ${Loop}
!macroend

Section "Phase Desk Host" SecHost
  DetailPrint "Installing Phase Desk Host…"
  !insertmacro RunPart host "${HOST_X64}" "${HOST_ARM64}" "/S"
  ${If} $0 != 0
    DetailPrint "Phase Desk Host was not installed (error $0)."
    StrCpy $Failed "$Failed$\r$\n•  Phase Desk Host (error $0)"
  ${EndIf}
SectionEnd

Section /o "Compatibility Options" SecCompat
  ${If} $Update == ""
    ; Its own page: each gaming part stays optional.
    DetailPrint "Choose the Compatibility Options to install…"
    !insertmacro RunPart compat "${COMPAT_X64}" "${COMPAT_ARM64}" ""
  ${Else}
    DetailPrint "Updating the Compatibility Options…"
    !insertmacro RunPart compat "${COMPAT_X64}" "${COMPAT_ARM64}" "/S"
  ${EndIf}
  ${If} $0 != 0
  ${AndIf} $0 != 1   ; 1: closed on its own page
    DetailPrint "The Compatibility Options were not installed (error $0)."
    StrCpy $Failed "$Failed$\r$\n•  Compatibility Options (error $0)"
  ${EndIf}
SectionEnd

Section "Phase Desk" SecClient
  DetailPrint "Installing Phase Desk…"
  !insertmacro RunPart client "${CLIENT_X64}" "${CLIENT_ARM64}" "/S"
  ${If} $0 != 0
    DetailPrint "Phase Desk was not installed (error $0)."
    StrCpy $Failed "$Failed$\r$\n•  Phase Desk (error $0)"
  ${EndIf}
SectionEnd

Section "-Finish"
  ${If} $Update == "client"
    ; Updated from inside Phase Desk, which closed for it: open it again (also when the update
    ; didn't install, so the user still has the app).
    Call OpenClient
  ${ElseIf} $Failed != ""
    MessageBox MB_ICONEXCLAMATION "Not everything was installed:$\r$\n$Failed$\r$\n$\r$\nCheck the internet connection (Phase Desk downloads Microsoft's Visual C++ runtime when it is missing) and run Phase Desk Setup again." /SD IDOK
  ${EndIf}
  ${If} $Failed != ""
    SetErrorLevel 2
  ${EndIf}
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecClient} "Phase Desk: connect to the desktops of your other computers."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecHost} "Phase Desk Host: lets your other computers connect to this one. It starts with Windows."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecCompat} "Gaming features (game controllers and more), for personal computers, not work computers. Turn on Compatibility Options in Phase Desk Host's settings first, then run Phase Desk Setup again."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

; Compatibility Options only go into an installed Phase Desk Host that has them turned on in
; its settings (read as the host reads it). $0: 1 when allowed.
Function CompatAllowed
  StrCpy $0 0
  ReadRegStr $1 HKLM "${HOST_KEY}" "InstallLocation"
  ${If} $1 == ""
  ${OrIfNot} ${FileExists} "$1\sunshine.exe"
    Return
  ${EndIf}
  nsExec::Exec `${PS} -Command "& { $$on = $$false; $$f = '$1\config\sunshine.conf'; if (Test-Path -LiteralPath $$f) { foreach ($$l in Get-Content -LiteralPath $$f) { if ($$l -match '^\s*pd_compatibility_options\s*=\s*(.*?)\s*$$') { $$v = $$matches[1]; $$on = ($$v -cin @('true','yes','enable','enabled','on')) -or $$v.Contains('1') } } }; if ($$on) { exit 0 } else { exit 1 } }"`
  Pop $2
  ${If} $2 == 0
    StrCpy $0 1
  ${EndIf}
FunctionEnd

Function .onInit
  ${If} ${IsNativeARM64}
    StrCpy $Arch "arm64"
  ${ElseIf} ${IsNativeAMD64}
    StrCpy $Arch "x64"
  ${Else}
    MessageBox MB_ICONSTOP "Phase Desk needs 64-bit Windows (x64 or ARM64)." /SD IDOK
    Abort
  ${EndIf}
  ${DisableX64FSRedirection}
  SetRegView 64

  ${GetParameters} $R0
  ClearErrors
  ${GetOptions} $R0 "/UPDATE=" $Update
  ReadRegStr $R1 HKLM "${CLIENT_KEY}" "InstallLocation"
  ReadRegStr $R2 HKLM "${HOST_KEY}" "InstallLocation"
  ReadRegStr $R3 HKLM "${COMPAT_KEY}" "InstallLocation"

  ${If} $Update == "client"
    !insertmacro UnselectSection ${SecHost}
    !insertmacro UnselectSection ${SecCompat}
    ${If} $R1 == ""
      !insertmacro UnselectSection ${SecClient}
    ${EndIf}
  ${ElseIf} $Update == "host"
    !insertmacro UnselectSection ${SecClient}
    ${If} $R2 == ""
      !insertmacro UnselectSection ${SecHost}
    ${EndIf}
    ${If} $R3 == ""
      !insertmacro UnselectSection ${SecCompat}
    ${Else}
      !insertmacro SelectSection ${SecCompat}
    ${EndIf}
  ${ElseIf} $Update != ""
    MessageBox MB_ICONSTOP "Unknown update: $Update" /SD IDOK
    Abort
  ${Else}
    ; What is installed already is ticked (an update of it). A new computer: Phase Desk.
    ${If} $R2 != ""
      !insertmacro SelectSection ${SecHost}
      ${If} $R1 == ""
        !insertmacro UnselectSection ${SecClient}
      ${EndIf}
    ${EndIf}
    Call CompatAllowed
    ${If} $0 == 1
      ${If} $R3 != ""
        !insertmacro SelectSection ${SecCompat}
      ${EndIf}
    ${Else}
      !insertmacro UnselectSection ${SecCompat}
      !insertmacro SetSectionFlag ${SecCompat} ${SF_RO}
    ${EndIf}
  ${EndIf}
FunctionEnd

Function ComponentsLeave
  ${IfNot} ${SectionIsSelected} ${SecClient}
  ${AndIfNot} ${SectionIsSelected} ${SecHost}
  ${AndIfNot} ${SectionIsSelected} ${SecCompat}
    MessageBox MB_ICONINFORMATION "Choose Phase Desk, Phase Desk Host, or both."
    Abort
  ${EndIf}
FunctionEnd

; The last page offers to open what was installed.
Function FinishShow
  ${IfNot} ${SectionIsSelected} ${SecClient}
    ${NSD_Uncheck} $mui.FinishPage.Run
    ShowWindow $mui.FinishPage.Run ${SW_HIDE}
  ${EndIf}
  ${IfNot} ${SectionIsSelected} ${SecHost}
    ${NSD_Uncheck} $mui.FinishPage.ShowReadme
    ShowWindow $mui.FinishPage.ShowReadme ${SW_HIDE}
  ${EndIf}
FunctionEnd

Function OpenClient
  ReadRegStr $1 HKLM "${CLIENT_KEY}" "InstallLocation"
  ${If} $1 != ""
    ; As the signed-in user, not as administrator: Explorer starts it.
    Exec `"$WINDIR\explorer.exe" "$1\PhaseDesk.exe"`
  ${EndIf}
FunctionEnd

Function OpenHostSettings
  ReadRegStr $1 HKLM "${HOST_KEY}" "InstallLocation"
  ${If} $1 != ""
    ; As Phase Desk Host's own installer does: its settings page in the browser.
    Exec `"$1\sunshine.exe" --shortcut`
  ${EndIf}
FunctionEnd
