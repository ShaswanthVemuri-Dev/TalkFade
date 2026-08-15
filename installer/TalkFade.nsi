Unicode true

!include "MUI2.nsh"
!include "x64.nsh"

!ifndef APP_EXE
!define APP_EXE "..\release\TalkFade.exe"
!endif
!ifndef OUTPUT_DIR
!define OUTPUT_DIR "..\release"
!endif
!ifndef APP_ICON
!define APP_ICON "..\resources\TalkFade.ico"
!endif

Name "TalkFade"
OutFile "${OUTPUT_DIR}\TalkFade-1.2.0-windows-installer.exe"
InstallDir "$LOCALAPPDATA\Programs\TalkFade"
InstallDirRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade" "InstallLocation"
RequestExecutionLevel user
SetCompressor /SOLID lzma
Icon "${APP_ICON}"
UninstallIcon "${APP_ICON}"
BrandingText "TalkFade"
VIProductVersion "1.2.0.0"
VIAddVersionKey "ProductName" "TalkFade"
VIAddVersionKey "FileDescription" "TalkFade setup"
VIAddVersionKey "FileVersion" "1.2.0"
VIAddVersionKey "ProductVersion" "1.2.0"
VIAddVersionKey "LegalCopyright" "Copyright 2026 DevReCon Softwares Pvt. Ltd."

!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\TalkFade.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Open TalkFade"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function .onInit
    ${IfNot} ${RunningX64}
        MessageBox MB_OK|MB_ICONSTOP "TalkFade requires 64 bit Windows."
        Abort
    ${EndIf}
    SetRegView 64
FunctionEnd

Function un.onInit
    SetRegView 64
FunctionEnd

Section "Install"
    SetOutPath "$INSTDIR"
    nsExec::ExecToLog '"$INSTDIR\TalkFade.exe" /quit'
    Sleep 250
    File /oname=TalkFade.exe "${APP_EXE}"
    Delete "$INSTDIR\TalkFade-*.ico"
    File /oname=TalkFade-1.2.0.ico "${APP_ICON}"
    WriteUninstaller "$INSTDIR\Uninstall.exe"

    CreateDirectory "$SMPROGRAMS\TalkFade"
    Delete "$SMPROGRAMS\TalkFade\TalkFade.lnk"
    Delete "$SMPROGRAMS\TalkFade\Uninstall TalkFade.lnk"
    CreateShortcut "$SMPROGRAMS\TalkFade\TalkFade.lnk" "$INSTDIR\TalkFade.exe" "" "$INSTDIR\TalkFade-1.2.0.ico" 0
    CreateShortcut "$SMPROGRAMS\TalkFade\Uninstall TalkFade.lnk" "$INSTDIR\Uninstall.exe" "" "$INSTDIR\TalkFade-1.2.0.ico" 0

    ReadRegStr $R0 HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade" "InstallLocation"
    ReadRegStr $R1 HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "TalkFade"
    ${If} $R0 == ""
        WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "TalkFade" '"$INSTDIR\TalkFade.exe" /background'
    ${ElseIf} $R1 != ""
        WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "TalkFade" '"$INSTDIR\TalkFade.exe" /background'
    ${EndIf}

    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade" "DisplayName" "TalkFade"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade" "DisplayVersion" "1.2.0"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade" "Publisher" "DevReCon Softwares Pvt. Ltd."
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade" "DisplayIcon" "$INSTDIR\TalkFade-1.2.0.ico"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade" "NoModify" 1
    WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade" "NoRepair" 1
    System::Call 'shell32::SHChangeNotify(i 0x00002000, i 0x0005, w "$SMPROGRAMS\TalkFade\TalkFade.lnk", p 0)'
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

Section "Uninstall"
    nsExec::ExecToLog '"$INSTDIR\TalkFade.exe" /quit'
    Sleep 350
    DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "TalkFade"
    DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\TalkFade"
    DeleteRegKey HKCU "Software\TalkFade"
    Delete "$SMPROGRAMS\TalkFade\TalkFade.lnk"
    Delete "$SMPROGRAMS\TalkFade\Uninstall TalkFade.lnk"
    RMDir "$SMPROGRAMS\TalkFade"
    Delete "$INSTDIR\TalkFade.exe"
    Delete "$INSTDIR\TalkFade-*.ico"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
SectionEnd
