; TikTok LIVE Dock v4 - Windows x64 NSIS installer.
;
; Build with scripts\build-installer.ps1. Required defines:
;   VERSION  application version (for example 4.0.0)
;   PAYLOAD  path to dist\payload
;   OUTFILE  output installer path
;
; Compile with /DTLD_TEST_INSTALL to build a non-elevated test variant that
; reads TLD_TEST_OBS_DIR and TLD_TEST_PLUGIN_DATA_DIR and skips registry writes.
; The test variant lets CI validate install/uninstall without touching the
; machine's real OBS installation.

Unicode true
!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"

!ifndef VERSION
    !define VERSION "4.0.0"
!endif
!ifndef PAYLOAD
    !error "PAYLOAD must be defined (path to dist\payload)"
!endif
!ifndef OUTFILE
    !define OUTFILE "..\dist\tiktok-live-dock-${VERSION}-win64-setup.exe"
!endif

!define APP_NAME "TikTok LIVE Dock"
!define APP_PUBLISHER "TikTok LIVE Dock contributors"
!define APP_ID "TikTokLIVEDock"
Name "${APP_NAME}"
BrandingText "${APP_NAME} ${VERSION}"
OutFile "${OUTFILE}"
Icon "${ICON}"
UninstallIcon "${ICON}"
ShowInstDetails show
ShowUnInstDetails show
SetCompressor /SOLID lzma

!ifdef TLD_TEST_INSTALL
    RequestExecutionLevel user
    InstallDir "$TEMP\TikTokLIVEDockTestInstall"
!else
    RequestExecutionLevel admin
    ; $INSTDIR is set in .onInit to %ProgramData%\obs-studio\plugins\tiktok-live-dock.
    ; NSIS has no $PROGRAMDATA constant; with SetShellVarContext all, $APPDATA is
    ; C:\ProgramData. A placeholder is used here because InstallDir is evaluated
    ; before .onInit runs.
    InstallDir "$TEMP\TikTokLIVEDockSetup"
!endif

Var OBSDIR

!define MUI_ABORTWARNING
!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"
!define MUI_WELCOMEPAGE_TITLE "${APP_NAME} ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "This installs the native OBS Studio plugin and its Rust backend for Windows x64.$\r$\n$\r$\nOBS Studio must be closed during installation. The installer detects your OBS installation automatically.$\r$\n$\r$\nYour settings and session history stay in %LOCALAPPDATA%\TikTokLIVEDock."
!define MUI_FINISHPAGE_TITLE "${APP_NAME} is ready"
!define MUI_FINISHPAGE_TEXT "Open OBS Studio and choose View > Docks > TikTok LIVE to show the Statistics, Activity, Alerts, Session and Settings docks.$\r$\n$\r$\nConfigure your TikTok username in the Session or Settings dock, then click Start monitoring."
!define MUI_FINISHPAGE_RUN "$OBSDIR\bin\64bit\obs64.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Start OBS Studio now"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function .onInit
    ; Locate OBS Studio.
    !ifdef TLD_TEST_INSTALL
        ReadEnvStr $OBSDIR "TLD_TEST_OBS_DIR"
        ReadEnvStr $INSTDIR "TLD_TEST_PLUGIN_DATA_DIR"
        ${If} $OBSDIR == ""
            SetErrorLevel 3
            Abort "TLD_TEST_OBS_DIR is not set for the test installer."
        ${EndIf}
        ${If} $INSTDIR == ""
            SetErrorLevel 3
            Abort "TLD_TEST_PLUGIN_DATA_DIR is not set for the test installer."
        ${EndIf}
    !else
        ; Production backend path: ProgramData\obs-studio\plugins\tiktok-live-dock.
        SetShellVarContext all
        StrCpy $INSTDIR "$APPDATA\obs-studio\plugins\tiktok-live-dock"

        SetRegView 64
        ReadRegStr $0 HKLM "SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio" "UninstallString"
        ${If} $0 == ""
            ReadRegStr $0 HKLM "SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio" "UninstallString"
        ${EndIf}
        ${If} $0 != ""
            StrCpy $1 $0
            StrCpy $0 $1 1
            ${If} $0 == '"'
                StrCpy $1 $1 "" 1
                StrCpy $1 $1 -1
            ${EndIf}
            ${GetParent} "$1" $OBSDIR
        ${EndIf}
        ${If} $OBSDIR == ""
            StrCpy $OBSDIR "$PROGRAMFILES64\obs-studio"
        ${EndIf}
    !endif

    ${IfNot} ${FileExists} "$OBSDIR\bin\64bit\obs64.exe"
        IfSilent 0 +2
        MessageBox MB_OK|MB_ICONSTOP "OBS Studio was not found at:$\r$\n$OBSDIR$\r$\n$\r$\nInstall OBS Studio first, or use the manual install script with -ObsRoot."
        SetErrorLevel 3
        Abort
    ${EndIf}

    ; Refuse to replace a DLL while OBS is using it. tasklist prints an INFO
    ; line (not an obs64.exe row) when no matching process exists.
    nsExec::ExecToStack 'tasklist.exe /FI "IMAGENAME eq obs64.exe" /NH'
    Pop $0
    Pop $1
    StrCpy $2 $1 5
    ${If} $0 == 0
    ${AndIf} $2 != "INFO:"
        IfSilent obs_running_abort
        MessageBox MB_OK|MB_ICONSTOP "OBS Studio is running. Close OBS Studio, then run setup again. OBS was not closed for you."
obs_running_abort:
        SetErrorLevel 2
        Abort
    ${EndIf}
FunctionEnd

Section "Install TikTok LIVE Dock" SecMain
    SetOutPath "$INSTDIR"
    File /r "${PAYLOAD}\plugin-data\*.*"
    WriteINIStr "$INSTDIR\install-info.ini" "install" "obsRoot" "$OBSDIR"
    WriteINIStr "$INSTDIR\install-info.ini" "install" "pluginDataDir" "$INSTDIR"
    WriteINIStr "$INSTDIR\install-info.ini" "install" "version" "${VERSION}"
    WriteUninstaller "$INSTDIR\uninstall.exe"

    SetOutPath "$OBSDIR\obs-plugins\64bit"
    File "${PAYLOAD}\obs-plugins\64bit\tiktok-live-dock.dll"

    !ifndef TLD_TEST_INSTALL
        WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock" "DisplayName" "${APP_NAME}"
        WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock" "DisplayVersion" "${VERSION}"
        WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock" "Publisher" "${APP_PUBLISHER}"
        WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock" "InstallLocation" "$INSTDIR"
        WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock" "DisplayIcon" "$INSTDIR\tiktok-live-dock.ico"
        WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock" "UninstallString" '"$INSTDIR\uninstall.exe"'
        WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
        WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock" "NoModify" 1
        WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock" "NoRepair" 1
    !endif
SectionEnd

Function un.onInit
    ReadINIStr $OBSDIR "$INSTDIR\install-info.ini" "install" "obsRoot"
    ${If} $OBSDIR == ""
        StrCpy $OBSDIR "$PROGRAMFILES64\obs-studio"
    ${EndIf}

    nsExec::ExecToStack 'tasklist.exe /FI "IMAGENAME eq obs64.exe" /NH'
    Pop $0
    Pop $1
    StrCpy $2 $1 5
    ${If} $0 == 0
    ${AndIf} $2 != "INFO:"
        IfSilent un_obs_running_abort
        MessageBox MB_OK|MB_ICONSTOP "OBS Studio is running. Close OBS Studio, then run the uninstaller again. OBS was not closed for you."
un_obs_running_abort:
        SetErrorLevel 2
        Abort
    ${EndIf}
FunctionEnd

Section "Uninstall"
    ; OBS is closed (checked in un.onInit). Stop any engine process left from
    ; this or a crashed session, then wait briefly so file handles are released.
    nsExec::Exec 'taskkill.exe /IM tld-engine.exe /F'
    Pop $0
    Sleep 600

    Delete "$OBSDIR\obs-plugins\64bit\tiktok-live-dock.dll"
    ${If} ${FileExists} "$OBSDIR\obs-plugins\64bit\tiktok-live-dock.dll"
        ${IfNot} ${Silent}
            MessageBox MB_OK|MB_ICONEXCLAMATION "The plugin DLL could not be removed. Close OBS Studio and remove it manually:$\r$\n$OBSDIR\obs-plugins\64bit\tiktok-live-dock.dll"
        ${EndIf}
        SetErrorLevel 4
    ${EndIf}

    RMDir /r "$INSTDIR"

    !ifndef TLD_TEST_INSTALL
        DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock"
        DeleteRegKey HKLM "Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock"
    !endif

    IfSilent un_done
    MessageBox MB_YESNO|MB_ICONQUESTION "Also delete saved settings and session history in %LOCALAPPDATA%\TikTokLIVEDock?" IDNO un_done
    RMDir /r "$LOCALAPPDATA\TikTokLIVEDock"
un_done:
SectionEnd
