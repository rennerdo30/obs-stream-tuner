; SPDX-License-Identifier: GPL-2.0-or-later
; Windows setup for Stream Tuner for OBS (NSIS 3). Built by scripts/package.ps1:
;   makensis /DVERSION=1.0.0 /DSRC=<staged plugin> /DOUTFILE=<file> installer\obs-gpu-select.nsi
;
; Installs to %ProgramData%\obs-studio\plugins\obs-gpu-select, the folder OBS
; reads plugins from, which keeps the plugin when OBS itself updates.
; The updater runs this setup with /S after OBS has closed.

!macro REQUIRE name
  !ifndef ${name}
    !error "Pass /D${name}=..."
  !endif
!macroend
!insertmacro REQUIRE VERSION
!insertmacro REQUIRE SRC
!insertmacro REQUIRE OUTFILE

Unicode true
ManifestDPIAware true
RequestExecutionLevel admin
AllowSkipFiles off ; a file that cannot be replaced has to fail the update
SetCompressor /SOLID lzma

!include MUI2.nsh
!include LogicLib.nsh
!include FileFunc.nsh
!include WordFunc.nsh
!include x64.nsh

!define PRODUCT "Stream Tuner for OBS"
; The first name of the project. Changing it would leave the old plugin installed.
!define PLUGIN "obs-gpu-select"
!define HELPER "bin\64bit\${PLUGIN}-helper.exe"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PLUGIN}"
!define WEBSITE "https://github.com/rennerdo30/obs-stream-tuner"
; The Qt version in older ones cannot load the plugin.
!define MIN_OBS 31001 ; major * 1000 + minor
!define WAIT_STEP_MS 500
!define WAIT_STEPS 60

Name "${PRODUCT}"
OutFile "${OUTFILE}"
BrandingText "${PRODUCT} ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${PRODUCT}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "${PRODUCT} setup"
VIAddVersionKey "LegalCopyright" "GPL-2.0-or-later"

Var ObsExe

!define MUI_ABORTWARNING
!define MUI_ICON "icon.ico"
!define MUI_UNICON "icon.ico"
!define MUI_WELCOMEFINISHPAGE_BITMAP "side.bmp"
!define MUI_WELCOMEFINISHPAGE_BITMAP_STRETCH AspectFitHeight
!define MUI_WELCOMEPAGE_TEXT "$(WelcomeText)"
!define MUI_FINISHPAGE_TEXT "$(FinishText)"
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "$(OpenObs)"
!define MUI_FINISHPAGE_RUN_FUNCTION OpenObs

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!define MUI_PAGE_CUSTOMFUNCTION_SHOW FinishShow
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
; Windows picks the matching language; everything else gets English.
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "German"

LangString WelcomeText ${LANG_ENGLISH} "This keeps your stream looking as good as your internet connection allows, and lets you choose the graphics card for OBS.$\r$\n$\r$\nPlease close OBS first, then click Install."
LangString WelcomeText ${LANG_GERMAN} "Damit sieht dein Stream immer so gut aus, wie es deine Internetverbindung erlaubt. Außerdem kannst du die Grafikkarte für OBS auswählen.$\r$\n$\r$\nBitte schließe zuerst OBS und klicke dann auf Installieren."
LangString FinishText ${LANG_ENGLISH} "Done! If your PC has two graphics cards, OBS asks you which one to use.$\r$\n$\r$\nThe settings are in OBS under Tools > Stream Tuner."
LangString FinishText ${LANG_GERMAN} "Fertig! Hat dein PC zwei Grafikkarten, fragt dich OBS, welche es benutzen soll.$\r$\n$\r$\nDie Einstellungen findest du in OBS unter Werkzeuge > Stream Tuner."
LangString OpenObs ${LANG_ENGLISH} "Open OBS now"
LangString OpenObs ${LANG_GERMAN} "OBS jetzt öffnen"
LangString ObsOpen ${LANG_ENGLISH} "OBS is still open. Please close it, then click Retry."
LangString ObsOpen ${LANG_GERMAN} "OBS ist noch offen. Bitte schließe es und klicke dann auf Wiederholen."
LangString ObsMissing ${LANG_ENGLISH} "OBS was not found on this PC. Please install OBS first (obsproject.com).$\r$\n$\r$\nIf you have OBS from Steam or in another folder, you can continue. Continue anyway?"
LangString ObsMissing ${LANG_GERMAN} "OBS wurde auf diesem PC nicht gefunden. Bitte installiere zuerst OBS (obsproject.com).$\r$\n$\r$\nHast du OBS über Steam oder in einem anderen Ordner, kannst du weitermachen. Trotzdem fortfahren?"
LangString ObsTooOld ${LANG_ENGLISH} "Your OBS is too old for this plugin. Please update OBS first (Help > Check for Updates), then open this setup again."
LangString ObsTooOld ${LANG_GERMAN} "Dein OBS ist zu alt für dieses Plugin. Bitte aktualisiere zuerst OBS (Hilfe > Nach Updates suchen) und öffne dieses Setup dann noch einmal."
LangString ResetFailed ${LANG_ENGLISH} "The graphics card setting of OBS could not be reset. If OBS does not start, install the plugin again and choose another card."
LangString ResetFailed ${LANG_GERMAN} "Die Grafikkarten-Einstellung von OBS ließ sich nicht zurücksetzen. Falls OBS nicht startet, installiere das Plugin noch einmal und wähle eine andere Karte."
LangString Needs64Bit ${LANG_ENGLISH} "This plugin needs 64-bit Windows."
LangString Needs64Bit ${LANG_GERMAN} "Dieses Plugin braucht ein 64-Bit-Windows."
LangString ResetName ${LANG_ENGLISH} "Reset OBS graphics card"
LangString ResetName ${LANG_GERMAN} "OBS-Grafikkarte zurücksetzen"

!macro INIT un
Function ${un}FindObs
  SetShellVarContext all ; $APPDATA is %ProgramData%, the Start menu is for all users
  StrCpy $INSTDIR "$APPDATA\obs-studio\plugins\${PLUGIN}"
  ReadRegStr $0 HKLM "Software\OBS Studio" ""
  ${If} $0 == ""
    StrCpy $0 "$PROGRAMFILES64\obs-studio"
  ${EndIf}
  StrCpy $ObsExe "$0\bin\64bit\obs64.exe"
  ${IfNot} ${FileExists} "$ObsExe"
    StrCpy $ObsExe ""
  ${EndIf}
FunctionEnd

; $1 = file; leaves 1 in $0 while a running program uses it.
Function ${un}IsInUse
  StrCpy $0 0
  ${If} $1 == ""
  ${OrIfNot} ${FileExists} "$1"
    Return
  ${EndIf}
  ClearErrors
  FileOpen $2 "$1" a
  ${If} ${Errors}
    StrCpy $0 1
  ${Else}
    FileClose $2
  ${EndIf}
FunctionEnd

; Interactive runs ask to close OBS. Silent runs wait 30 s, then fail with code 2.
Function ${un}WaitForObs
  StrCpy $3 0
  retry:
  StrCpy $1 "$ObsExe"
  Call ${un}IsInUse
  ${If} $0 == 0
    StrCpy $1 "$INSTDIR\bin\64bit\${PLUGIN}.dll"
    Call ${un}IsInUse
  ${EndIf}
  ${If} $0 == 0
    StrCpy $1 "$INSTDIR\${HELPER}"
    Call ${un}IsInUse
  ${EndIf}
  ${If} $0 == 0
    Return
  ${EndIf}
  IfSilent wait
  MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "$(ObsOpen)" IDRETRY retry
  SetErrorLevel 2
  Quit
  wait:
  ${If} $3 >= ${WAIT_STEPS}
    SetErrorLevel 2
    Quit
  ${EndIf}
  Sleep ${WAIT_STEP_MS}
  IntOp $3 $3 + 1
  Goto retry
FunctionEnd
!macroend
!insertmacro INIT ""
!insertmacro INIT "un."

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "$(Needs64Bit)" /SD IDOK
    Abort
  ${EndIf}
  Call FindObs
  ${If} $ObsExe == ""
    MessageBox MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2 "$(ObsMissing)" /SD IDYES IDYES +2
    Abort
  ${Else}
    ${GetFileVersion} "$ObsExe" $0
    ${WordFind} "$0" "." "+1" $1
    ${WordFind} "$0" "." "+2" $2
    IntOp $1 $1 * 1000
    IntOp $1 $1 + $2
    ${If} $1 < ${MIN_OBS}
      MessageBox MB_ICONEXCLAMATION "$(ObsTooOld)" /SD IDOK
      SetErrorLevel 3
      Quit
    ${EndIf}
  ${EndIf}
FunctionEnd

Function un.onInit
  Call un.FindObs
FunctionEnd

Function FinishShow
  ${If} $ObsExe == ""
    SendMessage $mui.FinishPage.Run ${BM_SETCHECK} ${BST_UNCHECKED} 0
    ShowWindow $mui.FinishPage.Run ${SW_HIDE}
  ${EndIf}
FunctionEnd

; Explorer opens the shortcut with the normal rights of the user. Started from
; here directly, OBS would run as administrator.
Function OpenObs
  ${GetParent} "$ObsExe" $0
  SetOutPath "$0"
  CreateShortcut "$INSTDIR\open-obs.lnk" "$ObsExe"
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\open-obs.lnk"'
FunctionEnd

Section "Install"
  Call WaitForObs
  SetOutPath "$INSTDIR"
  ; Normal users may create files below %ProgramData%. Not here: the
  ; uninstaller starts the helper from this folder as administrator.
  nsExec::Exec '"$SYSDIR\icacls.exe" "$INSTDIR" /inheritance:r /grant:r *S-1-5-18:(OI)(CI)F *S-1-5-32-544:(OI)(CI)F *S-1-5-32-545:(OI)(CI)RX'
  Pop $0
  ${If} $0 != 0
    SetErrorLevel 4
    Abort
  ${EndIf}
  SetOutPath "$INSTDIR\bin\64bit"
  File "${SRC}\bin\64bit\${PLUGIN}.dll"
  File "${SRC}\bin\64bit\${PLUGIN}-helper.exe"
  SetOutPath "$INSTDIR\data\locale"
  File "${SRC}\data\locale\*.ini"
  SetOutPath "$INSTDIR"
  File "${SRC}\LICENSE.txt"
  WriteUninstaller "$INSTDIR\uninstall.exe"

  ; An update may run in another language than the first install.
  Delete "$SMPROGRAMS\Reset OBS graphics card.lnk"
  Delete "$SMPROGRAMS\OBS-Grafikkarte zurücksetzen.lnk"
  CreateShortcut "$SMPROGRAMS\$(ResetName).lnk" "$INSTDIR\${HELPER}" "reset"

  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayName" "${PRODUCT}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "Publisher" "rennerdo30"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "URLInfoAbout" "${WEBSITE}"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\uninstall.exe"
  WriteRegStr HKLM "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKLM "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKLM "${UNINSTALL_KEY}" "EstimatedSize" "$0"
SectionEnd

Section "Uninstall"
  Call un.WaitForObs
  ; Without the plugin nobody could change the hidden setting back.
  ExecWait '"$INSTDIR\${HELPER}" reset --signed-in-user' $0
  ${If} $0 != 0
    MessageBox MB_ICONEXCLAMATION "$(ResetFailed)" /SD IDOK
  ${EndIf}
  Delete "$INSTDIR\bin\64bit\${PLUGIN}.dll"
  Delete "$INSTDIR\bin\64bit\${PLUGIN}-helper.exe"
  RMDir "$INSTDIR\bin\64bit"
  RMDir "$INSTDIR\bin"
  Delete "$INSTDIR\data\locale\en-US.ini"
  Delete "$INSTDIR\data\locale\de-DE.ini"
  RMDir "$INSTDIR\data\locale"
  RMDir "$INSTDIR\data"
  Delete "$INSTDIR\LICENSE.txt"
  Delete "$INSTDIR\open-obs.lnk"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\Reset OBS graphics card.lnk"
  Delete "$SMPROGRAMS\OBS-Grafikkarte zurücksetzen.lnk"
  DeleteRegKey HKLM "${UNINSTALL_KEY}"
SectionEnd
