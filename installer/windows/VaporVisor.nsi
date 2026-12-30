; VaporVisor Windows installer (NSIS 3)
; Copyright (C) 2026 chmaha, GPL-3.0-or-later

Unicode true
!include "MUI2.nsh"
!include "x64.nsh"

!ifndef VERSION
  !define VERSION "1.0.2"
!endif
!ifndef STAGE
  !error "STAGE must point at the staged files"
!endif
!ifndef OUTFILE
  !define OUTFILE "VaporVisor-${VERSION}-windows-x64.exe"
!endif

Name "VaporVisor ${VERSION}"
OutFile "${OUTFILE}"
InstallDir "$COMMONFILES64\VST3"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
ShowInstDetails show
BrandingText "VaporVisor ${VERSION}"

!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\VaporVisor"
!define DATA_DIR "$COMMONPROGRAMDATA\VaporVisor"

!define MUI_ABORTWARNING
!insertmacro MUI_PAGE_LICENSE "${STAGE}\LICENSE.txt"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "VaporVisor needs 64-bit Windows."
    Abort
  ${EndIf}
  SetRegView 64
FunctionEnd

Function un.onInit
  SetRegView 64
FunctionEnd

Section "VST3 plug-in" SecVST3
  SetOutPath "$COMMONFILES64\VST3"
  File /r "${STAGE}\VaporVisor.vst3"
SectionEnd

Section "CLAP plug-in" SecCLAP
  SetOutPath "$COMMONFILES64\CLAP"
  File "${STAGE}\VaporVisor.clap"
SectionEnd

Section "-Documents" SecData
  SetShellVarContext all
  SetOutPath "${DATA_DIR}"
  File "${STAGE}\LICENSE.txt"
  File "${STAGE}\THIRD_PARTY_NOTICES.md"
  File /nonfatal "${STAGE}\VaporVisor Manual.pdf"
  File /r "${STAGE}\licenses"
  WriteUninstaller "${DATA_DIR}\Uninstall VaporVisor.exe"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "VaporVisor"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "chmaha"
  WriteRegStr HKLM "${UNINST_KEY}" "URLInfoAbout" "https://github.com/chmaha/vaporvisor"
  WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" '"${DATA_DIR}\Uninstall VaporVisor.exe"'
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecVST3} "VaporVisor.vst3 in Common Files\VST3"
  !insertmacro MUI_DESCRIPTION_TEXT ${SecCLAP} "VaporVisor.clap in Common Files\CLAP"
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
  SetShellVarContext all
  RMDir /r "$COMMONFILES64\VST3\VaporVisor.vst3"
  Delete "$COMMONFILES64\CLAP\VaporVisor.clap"
  Delete "${DATA_DIR}\LICENSE.txt"
  Delete "${DATA_DIR}\THIRD_PARTY_NOTICES.md"
  Delete "${DATA_DIR}\VaporVisor Manual.pdf"
  RMDir /r "${DATA_DIR}\licenses"
  Delete "${DATA_DIR}\Uninstall VaporVisor.exe"
  RMDir "${DATA_DIR}"
  DeleteRegKey HKLM "${UNINST_KEY}"
SectionEnd
