; =============================================================================
; PintaTV — instalador de USO PERSONAL (NSIS 3). NO ES PARA DISTRIBUIR.
;
; Lo genera empaquetar_windows_personal.sh. Sirve para instalar PintaTV, compilado por uno
; mismo, en su propio equipo y abrirlo sin MSYS2. Incluye libmpv/FFmpeg (GPL): por eso el
; proyecto no publica binarios. Ver NO_DISTRIBUIR.txt.
; =============================================================================
Unicode true
SetCompressor /SOLID lzma
ManifestDPIAware true

!ifndef VERSION
  !error "Falta -DVERSION=x.y.z"
!endif
!ifndef DIST
  !error "Falta -DDIST=<carpeta dist-personal>"
!endif
!ifndef ROOT
  !define ROOT ".."
!endif
!ifndef OUTFILE
  !define OUTFILE "PintaTV-${VERSION}-win64-uso-personal.exe"
!endif

!define APP        "PintaTV"
!define EXE        "pintatv.exe"
!define PUBLISHER  "DonatellaTech"
!define WEBSITE    "https://donatellatech.com/Pinta/"
!define UNINSTKEY  "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP}"
!define FWRULE     "PintaTV (DonatellaTech)"

!include "MUI2.nsh"
!include "x64.nsh"
!include "FileFunc.nsh"

Name "${APP} ${VERSION} (uso personal)"
OutFile "${OUTFILE}"
InstallDir "$PROGRAMFILES64\${PUBLISHER}\${APP}"
RequestExecutionLevel admin
BrandingText "${APP} ${VERSION} — uso personal / personal use only"

VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=1033 "ProductName" "${APP} (personal use only)"
VIAddVersionKey /LANG=1033 "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=1033 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=1033 "CompanyName" "${PUBLISHER}"
VIAddVersionKey /LANG=1033 "FileDescription" "${APP} installer - personal use only, not for distribution"
VIAddVersionKey /LANG=1033 "LegalCopyright" "PintaTV code: Copyright (c) 2026 Carlos N. Perez-Montenegro (DonatellaTech), MIT. Includes GPL libraries."

!define MUI_ICON   "${ROOT}\assets\icon.ico"
!define MUI_UNICON "${ROOT}\assets\icon.ico"
!define MUI_ABORTWARNING
!define MUI_COMPONENTSPAGE_NODESC
!define MUI_WELCOMEPAGE_TEXT "$(WelcomeText)"
!define MUI_FINISHPAGE_RUN "$INSTDIR\bin\${EXE}"
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\NO_DISTRIBUIR.txt"
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED
!define MUI_FINISHPAGE_SHOWREADME_TEXT "NO_DISTRIBUIR.txt"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${DIST}\NO_DISTRIBUIR.txt"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Spanish"
!insertmacro MUI_LANGUAGE "Italian"

LangString WelcomeText ${LANG_ENGLISH} "This installs PintaTV ${VERSION}, built by you, on this computer.$\r$\n$\r$\nPERSONAL USE ONLY: this copy includes GPL-licensed libmpv and FFmpeg and must not be distributed. PintaTV is published as source code only.$\r$\n$\r$\nPintaTV's own code is MIT licensed; all third-party licenses are installed in the 'licenses' folder."
LangString WelcomeText ${LANG_SPANISH} "Se instalará en este equipo PintaTV ${VERSION}, compilado por usted.$\r$\n$\r$\nSOLO USO PERSONAL: esta copia incluye libmpv y FFmpeg con licencia GPL y no debe distribuirse. PintaTV se publica solo como código fuente.$\r$\n$\r$\nEl código de PintaTV tiene licencia MIT; todas las licencias de terceros se instalan en la carpeta 'licenses'."
LangString WelcomeText ${LANG_ITALIAN} "Verrà installato su questo computer PintaTV ${VERSION}, compilato da te.$\r$\n$\r$\nSOLO USO PERSONALE: questa copia include libmpv e FFmpeg con licenza GPL e non deve essere distribuita. PintaTV è pubblicato solo come codice sorgente.$\r$\n$\r$\nIl codice di PintaTV ha licenza MIT; tutte le licenze di terze parti sono installate nella cartella 'licenses'."
LangString SecMain    ${LANG_ENGLISH} "PintaTV (required)"
LangString SecMain    ${LANG_SPANISH} "PintaTV (obligatorio)"
LangString SecMain    ${LANG_ITALIAN} "PintaTV (obbligatorio)"
LangString SecDesktop ${LANG_ENGLISH} "Desktop shortcut"
LangString SecDesktop ${LANG_SPANISH} "Acceso directo en el escritorio"
LangString SecDesktop ${LANG_ITALIAN} "Collegamento sul desktop"
LangString SecFw      ${LANG_ENGLISH} "Allow in Windows Firewall (private networks only)"
LangString SecFw      ${LANG_SPANISH} "Permitir en el Firewall de Windows (solo redes privadas)"
LangString SecFw      ${LANG_ITALIAN} "Consenti in Windows Firewall (solo reti private)"
LangString Need64     ${LANG_ENGLISH} "PintaTV requires 64-bit Windows."
LangString Need64     ${LANG_SPANISH} "PintaTV necesita Windows de 64 bits."
LangString Need64     ${LANG_ITALIAN} "PintaTV richiede Windows a 64 bit."
LangString Licenses   ${LANG_ENGLISH} "Third-party licenses"
LangString Licenses   ${LANG_SPANISH} "Licencias de terceros"
LangString Licenses   ${LANG_ITALIAN} "Licenze di terze parti"

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "$(Need64)" /SD IDOK
    Abort
  ${EndIf}
  SetRegView 64
  ReadRegStr $0 HKLM "${UNINSTKEY}" "InstallLocation"
  StrCmp $0 "" +2
    StrCpy $INSTDIR $0
  !insertmacro MUI_LANGDLL_DISPLAY
FunctionEnd

Section "$(SecMain)" SEC_MAIN
  SectionIn RO
  SetShellVarContext all
  RMDir /r "$INSTDIR\bin"
  RMDir /r "$INSTDIR\lib"
  RMDir /r "$INSTDIR\share"
  RMDir /r "$INSTDIR\etc"
  RMDir /r "$INSTDIR\licenses"

  SetOutPath "$INSTDIR"
  File /r "${DIST}\*.*"
  WriteUninstaller "$INSTDIR\uninstall.exe"

  CreateDirectory "$SMPROGRAMS\${APP}"
  CreateShortcut "$SMPROGRAMS\${APP}\${APP}.lnk" "$INSTDIR\bin\${EXE}" "" "$INSTDIR\bin\${EXE}" 0
  CreateShortcut "$SMPROGRAMS\${APP}\$(Licenses).lnk" "$INSTDIR\licenses"

  WriteRegStr   HKLM "${UNINSTKEY}" "DisplayName"     "${APP} (uso personal)"
  WriteRegStr   HKLM "${UNINSTKEY}" "DisplayVersion"  "${VERSION}"
  WriteRegStr   HKLM "${UNINSTKEY}" "Publisher"       "${PUBLISHER}"
  WriteRegStr   HKLM "${UNINSTKEY}" "DisplayIcon"     "$INSTDIR\bin\${EXE}"
  WriteRegStr   HKLM "${UNINSTKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr   HKLM "${UNINSTKEY}" "URLInfoAbout"    "${WEBSITE}"
  WriteRegStr   HKLM "${UNINSTKEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr   HKLM "${UNINSTKEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKLM "${UNINSTKEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINSTKEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKLM "${UNINSTKEY}" "EstimatedSize" "$0"
SectionEnd

Section "$(SecDesktop)" SEC_DESKTOP
  SetShellVarContext all
  CreateShortcut "$DESKTOP\${APP}.lnk" "$INSTDIR\bin\${EXE}" "" "$INSTDIR\bin\${EXE}" 0
SectionEnd

Section "$(SecFw)" SEC_FW
  ; Sin esta regla los transmisores no pueden encontrar ni controlar el TV.
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="${FWRULE}"'
  Pop $0
  nsExec::ExecToLog 'netsh advfirewall firewall add rule name="${FWRULE}" dir=in action=allow program="$INSTDIR\bin\${EXE}" enable=yes profile=private'
  Pop $0
SectionEnd

Section "Uninstall"
  SetShellVarContext all
  SetRegView 64
  nsExec::ExecToLog 'netsh advfirewall firewall delete rule name="${FWRULE}"'
  Pop $0
  Delete "$DESKTOP\${APP}.lnk"
  RMDir /r "$SMPROGRAMS\${APP}"
  RMDir /r "$INSTDIR\bin"
  RMDir /r "$INSTDIR\lib"
  RMDir /r "$INSTDIR\share"
  RMDir /r "$INSTDIR\etc"
  RMDir /r "$INSTDIR\licenses"
  Delete "$INSTDIR\LICENSE"
  Delete "$INSTDIR\THIRD_PARTY_NOTICES.md"
  Delete "$INSTDIR\NO_DISTRIBUIR.txt"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
  RMDir "$INSTDIR\.."
  DeleteRegKey HKLM "${UNINSTKEY}"
SectionEnd

Function un.onInit
  SetRegView 64
  !insertmacro MUI_UNGETLANGUAGE
FunctionEnd
