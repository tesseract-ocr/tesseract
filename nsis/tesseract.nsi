; (C) Copyright 2010, Sergey Bronnikov
; (C) Copyright 2010-2012, Zdenko Podobný
; (C) Copyright 2015-2024 Stefan Weil
;
; Licensed under the Apache License, Version 2.0 (the "License");
; you may not use this file except in compliance with the License.
; You may obtain a copy of the License at
; http://www.apache.org/licenses/LICENSE-2.0
; Unless required by applicable law or agreed to in writing, software
; distributed under the License is distributed on an "AS IS" BASIS,
; WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
; See the License for the specific language governing permissions and
; limitations under the License.

; Links to NSIS documentation:
; https://nsis.sourceforge.io/Docs/Modern%20UI%202/Readme.html

; TODO:
; * Add Tesseract icon and images for installer.

; Command line options of the installer:
;
;   /S              Silent installation without any dialog.
;   /AllUsers       Install for all users (needs administrator rights).
;   /CurrentUser    Install for the current user.
;   /LANGUAGES=list Download additional language or script files. The list
;                   is separated by commas and uses the names of the files
;                   in tessdata_fast without the extension, for example
;                   /LANGUAGES=deu,por,script/Latin
;                   This works with and without /S.
;   /D=directory    Installation directory. This must be the last option,
;                   and the directory must not be quoted, even if it
;                   contains spaces.
;
; Example:
;
;   tesseract-ocr-w64-setup.exe /S /LANGUAGES=deu,por /D=C:\Tools\Tesseract

; Compressor. The default final installer is compressed with lzma (the
; highest-ratio compressor) for the smallest download. The capture pass of the
; two-pass signing build (see below) defines NOSOLID, in which case zlib is
; used instead: the capture pass only needs makensis to generate the
; uninstaller, and its payload is thrown away, so the fast compressor avoids
; paying the lzma cost on a discarded payload.
!ifdef NOSOLID
SetCompressor zlib
!else
SetCompressor /FINAL /SOLID lzma
SetCompressorDictSize 32
!endif

Unicode true

; Settings which normally should be passed as command line arguments.
;define CROSSBUILD
;define SHARED
;define W64
;define ARM64
!ifndef COMMENTS
!define COMMENTS "GitHub CI build"
!endif
!ifndef COMPANYNAME
!define COMPANYNAME "Open Source Community"
!endif
!ifndef SRCDIR
!define SRCDIR .
!endif
!ifndef VERSION
!define VERSION undefined
!endif

!define PRODUCT_NAME "Tesseract-OCR"
!define PRODUCT_VERSION "${VERSION}"
!define PRODUCT_PUBLISHER "Tesseract-OCR community"
!ifndef PRODUCT_WEB_SITE
!define PRODUCT_WEB_SITE "https://github.com/tesseract-ocr/tesseract"
!endif
!define GITHUB_RAW_FILE_URL \
  "https://raw.githubusercontent.com/tesseract-ocr/tessdata_fast/main"

!ifdef CROSSBUILD
!addincludedir ${SRCDIR}\nsis\include
!addplugindir Plugins/x86-unicode
!endif

!ifdef ARM64
; Installer for Windows on ARM (64 bit). W64 must be defined, too.
!define ARCH "aarch64"
!define SETUP "tesseract-ocr-arm64-setup"
!else
!ifdef W64
!define ARCH "x86_64"
!define SETUP "tesseract-ocr-w64-setup"
!else
!define ARCH "i686"
!define SETUP "tesseract-ocr-w32-setup"
!endif
!endif

# Name of program and file
!define OUTFILE "${SETUP}-${VERSION}.exe"
OutFile ${OUTFILE}

; Code signing (driven by the CI workflow, see nsis/build.sh).
;
; SIGNCODE (optional) is a local command that signs a PE file; %1 is the path
; of the file to sign. When set, !finalize signs the installer after it has
; been written, and !uninstfinalize signs the uninstaller. This is the
; single-pass local code-signing flow (used when a signer is available on the
; build machine, e.g. "make winsetup SIGNCODE=\"signtool sign ...\"").
;
; The uninstaller is a PE that makensis generates and embeds into the installer
; during the build, so it cannot be signed as a separate artifact after the
; fact: stock makensis has no option to embed a pre-built uninstaller, and the
; !uninstfinalize hook runs a local command on the build machine during the
; build. For cloud signing (SignPath) the CI workflow therefore runs makensis
; twice. It passes -DSIGN_DIR (the directory the uninstaller is signed in) and
; either -DCAPTURE or -DEMBED; depending on that, UNINST_CMD is set to a local
; cp command that !uninstfinalize runs with the freshly generated uninstaller
; as %1:
;   * capture pass - copy the raw uninstaller into SIGN_DIR, where it is signed
;     together with the Tesseract binaries (the installer built in this pass is
;     discarded);
;   * embed pass - overwrite the freshly generated uninstaller with the signed
;     one from SIGN_DIR before makensis embeds it.
; In these two passes SIGNCODE is not set, so the installer itself is not
; signed via !finalize; it is signed as a separate artifact instead. The
; capture pass also defines NOSOLID (see the SetCompressor block above) so that
; the discarded payload is compressed with fast zlib instead of slow lzma. When
; neither UNINST_CMD nor SIGNCODE is set, the uninstaller is embedded unsigned
; (the manual build).
!ifdef SIGN_DIR
  !ifdef CAPTURE
  !define UNINST_CMD "cp %1 ${SIGN_DIR}/tesseract-uninstall.exe"
  !else
  !define UNINST_CMD "cp ${SIGN_DIR}/tesseract-uninstall.exe %1"
  !endif
!endif
!ifdef SIGNCODE
!finalize "${SIGNCODE} %1"
!endif
!ifdef UNINST_CMD
; Stop if the copy fails. Otherwise the installer would get an unsigned
; uninstaller without any notice.
!uninstfinalize "${UNINST_CMD}" = 0
!else
!ifdef SIGNCODE
!uninstfinalize "${SIGNCODE} %1"
!endif
!endif

!ifndef PREFIX
!define PREFIX "../clang64"
!endif
!define BINDIR "${PREFIX}/bin"

# General Definitions
Name "${PRODUCT_NAME}"
Caption "${PRODUCT_NAME} ${VERSION}"
!ifndef CROSSBUILD
BrandingText /TRIMCENTER "(c) 2010-2019 ${PRODUCT_NAME}"
!endif

; File properties.
!define /date DATEVERSION "%Y%m%d%H%M%S"
VIProductVersion "${VERSION}"
VIAddVersionKey "ProductName" "${PRODUCT_NAME}"
VIAddVersionKey "Comments" "${COMMENTS}"
VIAddVersionKey "CompanyName" "${COMPANYNAME}"
VIAddVersionKey "FileDescription" "Tesseract OCR"
!define /date DATETIME "%Y-%m-%d-%H-%M-%S"
VIAddVersionKey "FileVersion" "${DATETIME}"
VIAddVersionKey "InternalName" "Tesseract"
VIAddVersionKey "LegalCopyright" "Apache-2.0"
#VIAddVersionKey "LegalTrademarks" ""
VIAddVersionKey "OriginalFilename" "${OUTFILE}"
VIAddVersionKey "ProductVersion" "${VERSION}"

!define REGKEY "SOFTWARE\${PRODUCT_NAME}"
; HKLM (all users) vs HKCU (current user) defines
!define env_hklm 'HKLM "SYSTEM\CurrentControlSet\Control\Session Manager\Environment"'
!define env_hkcu 'HKCU "Environment"'

# MultiUser Symbol Definitions
# https://nsis.sourceforge.io/Docs/MultiUser/Readme.html
!define MULTIUSER_EXECUTIONLEVEL Highest
!define MULTIUSER_MUI
!define MULTIUSER_INSTALLMODE_DEFAULT_REGISTRY_KEY "${REGKEY}"
!define MULTIUSER_INSTALLMODE_DEFAULT_REGISTRY_VALUENAME MultiUserInstallMode
!define MULTIUSER_INSTALLMODE_COMMANDLINE
!define MULTIUSER_INSTALLMODE_INSTDIR ${PRODUCT_NAME}
!define MULTIUSER_INSTALLMODE_INSTDIR_REGISTRY_KEY "${REGKEY}"
!define MULTIUSER_INSTALLMODE_INSTDIR_REGISTRY_VALUENAME "Path"
!define MULTIUSER_INSTALLMODE_FUNCTION InstallModeSelected
!ifdef W64
!define MULTIUSER_USE_PROGRAMFILES64
!endif

# MUI Symbol Definitions
!define MUI_ABORTWARNING
!define MUI_COMPONENTSPAGE_SMALLDESC
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_BITMAP_NOSTRETCH
!define MUI_ICON "${NSISDIR}\Contrib\Graphics\Icons\modern-install-blue-full.ico"
!define MUI_FINISHPAGE_LINK "View Tesseract on GitHub"
!define MUI_FINISHPAGE_LINK_LOCATION "https://github.com/tesseract-ocr/tesseract"
!define MUI_FINISHPAGE_NOAUTOCLOSE
!ifdef SHOW_README
; Showing the README does not work.
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\doc\README.md"
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION ShowReadme
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Show README"
!endif
!define MUI_STARTMENUPAGE_REGISTRY_ROOT SHCTX
!define MUI_STARTMENUPAGE_REGISTRY_KEY ${REGKEY}
!define MUI_STARTMENUPAGE_REGISTRY_VALUENAME StartMenuGroup
!define MUI_STARTMENUPAGE_DEFAULTFOLDER ${PRODUCT_NAME}
!define MUI_UNICON "${NSISDIR}\Contrib\Graphics\Icons\orange-uninstall.ico"
!define MUI_UNFINISHPAGE_NOAUTOCLOSE
!define MUI_WELCOMEPAGE_TITLE_3LINES

# Included files
!include MultiUser.nsh
!include Sections.nsh
!include MUI2.nsh
!include LogicLib.nsh
!include FileFunc.nsh
!include winmessages.nsh # include for some of the windows messages defines

# Variables
Var StartMenuGroup
; Define user variables
Var OLD_KEY
; Install mode for which UninstallOldVersion was already called.
Var ReinstallCheckedMode
; 1 if the uninstaller belongs to a registered installation, see un.onInit.
Var UninstallRegistered
; Installation directory from the command line (/D=directory) or empty.
Var CmdLineInstDir
; List of the language files which were downloaded. Each name is followed
; by a comma.
Var DownloadedLangs

# Installer pages
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${SRCDIR}\LICENSE"
!insertmacro MULTIUSER_PAGE_INSTALLMODE
  Page custom PageReinstall PageLeaveReinstall
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_STARTMENU Application $StartMenuGroup
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

# Languages
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "French"
!insertmacro MUI_LANGUAGE "German"
!insertmacro MUI_LANGUAGE "Italian"
!insertmacro MUI_LANGUAGE "Portuguese"
!insertmacro MUI_LANGUAGE "Russian"
!insertmacro MUI_LANGUAGE "Slovak"
!insertmacro MUI_LANGUAGE "Spanish"
!insertmacro MUI_LANGUAGE "SpanishInternational"

# Installer attributes
ShowInstDetails hide
InstProgressFlags smooth colored
XPStyle on
SpaceTexts
CRCCheck on
InstProgressFlags smooth colored
CRCCheck On  # Do a CRC check before installing

!macro Download_Lang_Data Lang
  ; Download traineddata file.
  DetailPrint "Download: ${Lang} language file"
  inetc::get /caption "Downloading ${Lang} language file" \
      "${GITHUB_RAW_FILE_URL}/${Lang}.traineddata" $INSTDIR/tessdata/${Lang}.traineddata \
      /END
    Pop $0 # return value = exit code, "OK" if OK
    StrCmp $0 "OK" +2
    MessageBox MB_OK|MB_ICONEXCLAMATION \
      "Download error. Status of ${Lang}: $0. Click OK to continue." /SD IDOK
    StrCpy $DownloadedLangs "$DownloadedLangs${Lang},"
!macroend

Section -Main SEC0000
  ; mark as read only component
  SectionIn RO
  SetOutPath "$INSTDIR"
  # files included in distribution
  File ${BINDIR}/tesseract.exe
  File ${BINDIR}/libtesseract-*.dll
!ifdef CROSSBUILD
  File ../dll/*.dll
!endif
  File winpath.exe
  File ../doc/*.html
  CreateDirectory "$INSTDIR\tessdata"
  SetOutPath "$INSTDIR\tessdata"
  File ${PREFIX}/share/tessdata/neural_lines.bin
  File ${PREFIX}/share/tessdata/pdf.ttf
  CreateDirectory "$INSTDIR\tessdata\configs"
  SetOutPath "$INSTDIR\tessdata\configs"
  File ${PREFIX}/share/tessdata/configs/*
  CreateDirectory "$INSTDIR\tessdata\script"
  CreateDirectory "$INSTDIR\tessdata\tessconfigs"
  SetOutPath "$INSTDIR\tessdata\tessconfigs"
  File ${PREFIX}/share/tessdata/tessconfigs/*
  CreateDirectory "$INSTDIR\doc"
  SetOutPath "$INSTDIR\doc"
  File ${SRCDIR}\AUTHORS
  File ${SRCDIR}\LICENSE
  File ${SRCDIR}\README.md
!ifdef SBOM
  ; Software bill of materials for the installer (see nsis/make_sbom.py).
  File /oname=sbom.spdx.json "${SBOM}"
!endif
##  File ${SRCDIR}\ReleaseNotes
SectionEnd

Section "ScrollView" SecScrollView
  SectionIn 1
  SetOutPath "$INSTDIR\tessdata"
  File ${PREFIX}/share/tessdata/*.jar
SectionEnd

Section "Training Tools" SecTr
  SectionIn 1
  SetOutPath "$INSTDIR"
  File /x tesseract.exe ${BINDIR}/*.exe
SectionEnd

!define UNINST_EXE "$INSTDIR\tesseract-uninstall.exe"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${PRODUCT_NAME}"

Section -post SEC0001
!ifdef W64
  SetRegView 64
!endif
  ; Store installation folder.
  ; SHCTX is HKLM for an installation for all users and HKCU for an
  ; installation for the current user, which must not need administrator
  ; rights. MultiUser.nsh selects it together with the shell folders.
  WriteRegStr SHCTX "${REGKEY}" "Path" "$INSTDIR"
  WriteRegStr SHCTX "${REGKEY}" "Mode" $MultiUser.InstallMode
  ; MultiUser.nsh reads this value to get the default mode of the
  ; installer and the mode of the uninstaller.
  WriteRegStr SHCTX "${REGKEY}" \
    "${MULTIUSER_INSTALLMODE_DEFAULT_REGISTRY_VALUENAME}" $MultiUser.InstallMode
  WriteRegStr SHCTX "${REGKEY}" "InstallDir" "$INSTDIR"
  WriteRegStr SHCTX "${REGKEY}" "CurrentVersion" "${VERSION}"
  WriteRegStr SHCTX "${REGKEY}" "Uninstaller" "${UNINST_EXE}"
  ;WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\App Paths\tesseract.exe" "$INSTDIR\tesseract.exe"
  ;WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Run" "Tesseract-OCR" "$INSTDIR\tesseract.exe"
  ; Register to Add/Remove program in control panel
  WriteRegStr SHCTX "${UNINST_KEY}" "DisplayName" "${PRODUCT_NAME} - open source OCR engine"
  WriteRegStr SHCTX "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr SHCTX "${UNINST_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
  WriteRegStr SHCTX "${UNINST_KEY}" "URLInfoAbout" "${PRODUCT_WEB_SITE}"
  WriteRegStr SHCTX "${UNINST_KEY}" "DisplayIcon" "${UNINST_EXE}"
  WriteRegStr SHCTX "${UNINST_KEY}" "UninstallString" '"${UNINST_EXE}"'
  WriteRegStr SHCTX "${UNINST_KEY}" "QuietUninstallString" '"${UNINST_EXE}" /S'
  WriteRegDWORD SHCTX "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD SHCTX "${UNINST_KEY}" "NoRepair" 1
  ;Create uninstaller
  WriteUninstaller "${UNINST_EXE}"
  ;ExecShell "open" "https://github.com/tesseract-ocr/tesseract"
  ;ExecShell "open" '"$INSTDIR"'
  ;BringToFront
SectionEnd

Section "Shortcuts creation" SecCS
  SetOutPath $INSTDIR
  CreateDirectory "$SMPROGRAMS\${PRODUCT_NAME}"
  CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}\Console.lnk" "$INSTDIR\winpath.exe" "cmd"
  CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}\Dokumentation.lnk" "$INSTDIR\tesseract.1.html"
  CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}\Homepage.lnk" "${PRODUCT_WEB_SITE}"
  CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}\ReadMe.lnk" "${PRODUCT_WEB_SITE}/wiki/ReadMe"
  CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}\FAQ.lnk" "${PRODUCT_WEB_SITE}/wiki/FAQ"
  CreateShortCut "$SMPROGRAMS\${PRODUCT_NAME}\Uninstall.lnk" "${UNINST_EXE}" "" "${UNINST_EXE}" 0
  ;CreateShortCut "$DESKTOP\Tesseract-OCR.lnk" "$INSTDIR\tesseract.exe" "" "$INSTDIR\tesseract.exe" 0
  ;CreateShortCut "$QUICKLAUNCH\.lnk" "$INSTDIR\tesseract.exe" "" "$INSTDIR\tesseract.exe" 0
SectionEnd

; Language files
SectionGroup "Language data" SecGrp_LD
    Section "English" SecLang_eng
    SectionIn RO
      !insertmacro Download_Lang_Data eng
    SectionEnd

    Section "Orientation and script detection" SecLang_osd
    SectionIn 1
      !insertmacro Download_Lang_Data osd
    SectionEnd
SectionGroupEnd

; Download script files
SectionGroup "Additional script data (download)" SecGrp_ASD
  Section /o "Arabic script" SecLang_Arabic
    AddSize 8880
    !insertmacro Download_Lang_Data script/Arabic
  SectionEnd

  Section /o "Armenian script" SecLang_Armenian
    AddSize 7510
    !insertmacro Download_Lang_Data script/Armenian
  SectionEnd

  Section /o "Bengali script" SecLang_Bengali
    AddSize 5450
    !insertmacro Download_Lang_Data script/Bengali
  SectionEnd

  Section /o "Canadian Aboriginal script" SecLang_Canadian_Aboriginal
    AddSize 6850
    !insertmacro Download_Lang_Data script/Canadian_Aboriginal
  SectionEnd

  Section /o "Cherokee script" SecLang_Cherokee
    AddSize 4040
    !insertmacro Download_Lang_Data script/Cherokee
  SectionEnd

  Section /o "Cyrillic script" SecLang_Cyrillic
    AddSize 27900
    !insertmacro Download_Lang_Data script/Cyrillic
  SectionEnd

  Section /o "Devanagari script" SecLang_Devanagari
    AddSize 17100
    !insertmacro Download_Lang_Data script/Devanagari
  SectionEnd

  Section /o "Ethiopic script" SecLang_Ethiopic
    AddSize 8650
    !insertmacro Download_Lang_Data script/Ethiopic
  SectionEnd

  Section /o "Fraktur script" SecLang_Fraktur
    AddSize 10400
    !insertmacro Download_Lang_Data script/Fraktur
  SectionEnd

  Section /o "Georgian script" SecLang_Georgian
    AddSize 6630
    !insertmacro Download_Lang_Data script/Georgian
  SectionEnd

  Section /o "Greek script" SecLang_Greek
    AddSize 2900
    !insertmacro Download_Lang_Data script/Greek
  SectionEnd

  Section /o "Gujarati script" SecLang_Gujarati
    AddSize 4780
    !insertmacro Download_Lang_Data script/Gujarati
  SectionEnd

  Section /o "Gurmukhi script" SecLang_Gurmukhi
    AddSize 4020
    !insertmacro Download_Lang_Data script/Gurmukhi
  SectionEnd

  Section /o "Han Simplified script" SecLang_HanS
    AddSize 5700
    !insertmacro Download_Lang_Data script/HanS
  SectionEnd

  Section /o "Han Simplified vertical script" SecLang_HanS_vert
    AddSize 5304
    !insertmacro Download_Lang_Data script/HanS_vert
  SectionEnd

  Section /o "Han Traditional script" SecLang_HanT
    AddSize 5200
    !insertmacro Download_Lang_Data script/HanT
  SectionEnd

  Section /o "Han Traditional vertical script" SecLang_HanT_vert
    AddSize 5200
    !insertmacro Download_Lang_Data script/HanT_vert
  SectionEnd

  Section /o "Hangul script" SecLang_Hangul
    AddSize 4620
    !insertmacro Download_Lang_Data script/Hangul
  SectionEnd

  Section /o "Hangul vertical script" SecLang_Hangul_vert
    AddSize 4510
    !insertmacro Download_Lang_Data script/Hangul_vert
  SectionEnd

  Section /o "Hebrew script" SecLang_Hebrew
    AddSize 4640
    !insertmacro Download_Lang_Data script/Hebrew
  SectionEnd

  Section /o "Japanese script" SecLang_Japanese
    AddSize 5610
    !insertmacro Download_Lang_Data script/Japanese
  SectionEnd

  Section /o "Japanese vertical script" SecLang_Japanese_vert
    AddSize 6150
    !insertmacro Download_Lang_Data script/Japanese_vert
  SectionEnd

  Section /o "Kannada script" SecLang_Kannada
    AddSize 6460
    !insertmacro Download_Lang_Data script/Kannada
  SectionEnd

  Section /o "Khmer script" SecLang_Khmer
    AddSize 4270
    !insertmacro Download_Lang_Data script/Khmer
  SectionEnd

  Section /o "Lao script" SecLang_Script_Lao
    AddSize 9640
    !insertmacro Download_Lang_Data script/Lao
  SectionEnd

  Section /o "Latin script" SecLang_Latin
    AddSize 85200
    !insertmacro Download_Lang_Data script/Latin
  SectionEnd

  Section /o "Malayalam script" SecLang_Malayalam
    AddSize 8590
    !insertmacro Download_Lang_Data script/Malayalam
  SectionEnd

  Section /o "Myanmar script" SecLang_Myanmar
    AddSize 7480
    !insertmacro Download_Lang_Data script/Myanmar
  SectionEnd

  Section /o "Oriya script" SecLang_Oriya
    AddSize 5480
    !insertmacro Download_Lang_Data script/Oriya
  SectionEnd

  Section /o "Sinhala script" SecLang_Sinhala
    AddSize 4560
    !insertmacro Download_Lang_Data script/Sinhala
  SectionEnd

  Section /o "Syriac script" SecLang_Syriac
    AddSize 5530
    !insertmacro Download_Lang_Data script/Syriac
  SectionEnd

  Section /o "Tamil script" SecLang_Tamil
    AddSize 6760
    !insertmacro Download_Lang_Data script/Tamil
  SectionEnd

  Section /o "Telugu script" SecLang_Telugu
    AddSize 6180
    !insertmacro Download_Lang_Data script/Telugu
  SectionEnd

  Section /o "Thaana script" SecLang_Thaana
    AddSize 5770
    !insertmacro Download_Lang_Data script/Thaana
  SectionEnd

  Section /o "Thai script" SecLang_Thai
    AddSize 4050
    !insertmacro Download_Lang_Data script/Thai
  SectionEnd

  Section /o "Tibetan script" SecLang_Tibetan
    AddSize 5440
    !insertmacro Download_Lang_Data script/Tibetan
  SectionEnd

  Section /o "Vietnamese script" SecLang_Vietnamese
    AddSize 1590
    !insertmacro Download_Lang_Data script/Vietnamese
  SectionEnd

SectionGroupEnd

; Download language files
SectionGroup "Additional language data (download)" SecGrp_ALD
  Section /o "Math / equation detection module" SecLang_equ
    AddSize 2200
    !insertmacro Download_Lang_Data equ
  SectionEnd

  ; The language names are documented here:
  ; https://github.com/tesseract-ocr/tesseract/blob/main/doc/tesseract.1.asc#languages
  ; The sections are sorted by the names which the installer shows.

  Section /o "Afrikaans" SecLang_afr
    AddSize 2530
    !insertmacro Download_Lang_Data afr
  SectionEnd

  Section /o "Albanian" SecLang_sqi
    AddSize 1790
    !insertmacro Download_Lang_Data sqi
  SectionEnd

  Section /o "Amharic" SecLang_amh
    AddSize 5220
    !insertmacro Download_Lang_Data amh
  SectionEnd

  Section /o "Arabic" SecLang_ara
    AddSize 1370
    !insertmacro Download_Lang_Data ara
  SectionEnd

  Section /o "Armenian" SecLang_hye
    AddSize 3300
    !insertmacro Download_Lang_Data hye
  SectionEnd

  Section /o "Assamese" SecLang_asm
    AddSize 1950
    !insertmacro Download_Lang_Data asm
  SectionEnd

  Section /o "Azerbaijani" SecLang_aze
    AddSize 3360
    !insertmacro Download_Lang_Data aze
  SectionEnd

  Section /o "Azerbaijani (Cyrillic)" SecLang_aze_cyrl
    AddSize 1850
    !insertmacro Download_Lang_Data aze_cyrl
  SectionEnd

  Section /o "Basque" SecLang_eus
    AddSize 4940
    !insertmacro Download_Lang_Data eus
  SectionEnd

  Section /o "Belarusian" SecLang_bel
    AddSize 3520
    !insertmacro Download_Lang_Data bel
  SectionEnd

  Section /o "Bengali" SecLang_ben
    AddSize 836
    !insertmacro Download_Lang_Data ben
  SectionEnd

  Section /o "Bosnian" SecLang_bos
    AddSize 2380
    !insertmacro Download_Lang_Data bos
  SectionEnd

  Section /o "Breton" SecLang_bre
    AddSize 6188
    !insertmacro Download_Lang_Data bre
  SectionEnd

  Section /o "Bulgarian" SecLang_bul
    AddSize 1600
    !insertmacro Download_Lang_Data bul
  SectionEnd

  Section /o "Burmese" SecLang_mya
    AddSize 4430
    !insertmacro Download_Lang_Data mya
  SectionEnd

  Section /o "Catalan" SecLang_cat
    AddSize 1090
    !insertmacro Download_Lang_Data cat
  SectionEnd

  Section /o "Cebuano" SecLang_ceb
    AddSize 699
    !insertmacro Download_Lang_Data ceb
  SectionEnd

  Section /o "Central Khmer" SecLang_khm
    AddSize 1380
    !insertmacro Download_Lang_Data khm
  SectionEnd

  Section /o "Cherokee" SecLang_chr
    AddSize 366
    !insertmacro Download_Lang_Data chr
  SectionEnd

  Section /o "Chinese (Simplified)" SecLang_chi_sim
    AddSize 2350
    !insertmacro Download_Lang_Data chi_sim
  SectionEnd

  Section /o "Chinese (Simplified vertical)" SecLang_chi_sim_vert
    AddSize 1840
    !insertmacro Download_Lang_Data chi_sim_vert
  SectionEnd

  Section /o "Chinese (Traditional)" SecLang_chi_tra
    AddSize 2260
    !insertmacro Download_Lang_Data chi_tra
  SectionEnd

  Section /o "Chinese (Traditional vertical)" SecLang_chi_tra_vert
    AddSize 1740
    !insertmacro Download_Lang_Data chi_tra_vert
  SectionEnd

  Section /o "Corsican" SecLang_cos
    AddSize 2190
    !insertmacro Download_Lang_Data cos
  SectionEnd

  Section /o "Croatian" SecLang_hrv
    AddSize 3910
    !insertmacro Download_Lang_Data hrv
  SectionEnd

  Section /o "Czech" SecLang_ces
    AddSize 3620
    !insertmacro Download_Lang_Data ces
  SectionEnd

  Section /o "Danish" SecLang_dan
    AddSize 2460
    !insertmacro Download_Lang_Data dan
  SectionEnd

  Section /o "Divehi" SecLang_div
    AddSize 1690
    !insertmacro Download_Lang_Data div
  SectionEnd

  Section /o "Dutch; Flemish" SecLang_nld
    AddSize 5770
    !insertmacro Download_Lang_Data nld
  SectionEnd

  Section /o "Dzongkha" SecLang_dzo
    AddSize 439
    !insertmacro Download_Lang_Data dzo
  SectionEnd

  Section /o "English - Middle (1100-1500)" SecLang_enm
    AddSize 2960
    !insertmacro Download_Lang_Data enm
  SectionEnd

  Section /o "Esperanto" SecLang_epo
    AddSize 4510
    !insertmacro Download_Lang_Data epo
  SectionEnd

  Section /o "Estonian" SecLang_est
    AddSize 4250
    !insertmacro Download_Lang_Data est
  SectionEnd

  Section /o "Faroese" SecLang_fao
    AddSize 3280
    !insertmacro Download_Lang_Data fao
  SectionEnd

  Section /o "Filipino" SecLang_fil
    AddSize 1760
    !insertmacro Download_Lang_Data fil
  SectionEnd

 Section /o "Finnish" SecLang_fin
    AddSize 7500
    !insertmacro Download_Lang_Data fin
  SectionEnd

  Section /o "French" SecLang_fra
    AddSize 1080
    !insertmacro Download_Lang_Data fra
  SectionEnd

 Section /o "French - Middle (ca. 1400-1600)" SecLang_frm
    AddSize 1930
    !insertmacro Download_Lang_Data frm
  SectionEnd

  Section /o "Frisian (Western)" SecLang_fry
    AddSize 1820
    !insertmacro Download_Lang_Data fry
  SectionEnd

  Section /o "Gaelic (Scots)" SecLang_gla
    AddSize 2930
    !insertmacro Download_Lang_Data gla
  SectionEnd

  Section /o "Galician" SecLang_glg
    AddSize 2440
    !insertmacro Download_Lang_Data glg
  SectionEnd

  Section /o "Georgian" SecLang_kat
    AddSize 2410
    !insertmacro Download_Lang_Data kat
  SectionEnd

  Section /o "Georgian (Old)" SecLang_kat_old
    AddSize 413
    !insertmacro Download_Lang_Data kat_old
  SectionEnd

  Section /o "German" SecLang_deu
    AddSize 1450
    !insertmacro Download_Lang_Data deu
  SectionEnd

 Section /o "German Fraktur" SecLang_deu_latf
    AddSize 6130
    !insertmacro Download_Lang_Data deu_latf
  SectionEnd

  Section /o "Greek" SecLang_ell
    AddSize 1350
    !insertmacro Download_Lang_Data ell
  SectionEnd

  Section /o "Greek, Ancient (-1453)" SecLang_grc
    AddSize 2140
    !insertmacro Download_Lang_Data grc
  SectionEnd

  Section /o "Gujarati" SecLang_guj
    AddSize 1350
    !insertmacro Download_Lang_Data guj
  SectionEnd

  Section /o "Haitian" SecLang_hat
    AddSize 1890
    !insertmacro Download_Lang_Data hat
  SectionEnd

  Section /o "Hebrew" SecLang_heb
    AddSize 939
    !insertmacro Download_Lang_Data heb
  SectionEnd

  Section /o "Hindi" SecLang_hin
    AddSize 1070
    !insertmacro Download_Lang_Data hin
  SectionEnd

  Section /o "Hungarian" SecLang_hun
    AddSize 5050
    !insertmacro Download_Lang_Data hun
  SectionEnd

  Section /o "Icelandic" SecLang_isl
    AddSize 2170
    !insertmacro Download_Lang_Data isl
  SectionEnd

  Section /o "Indonesian" SecLang_ind
    AddSize 1070
    !insertmacro Download_Lang_Data ind
  SectionEnd

  Section /o "Inuktitut" SecLang_iku
    AddSize 2670
    !insertmacro Download_Lang_Data iku
  SectionEnd

  Section /o "Irish" SecLang_gle
    AddSize 1130
    !insertmacro Download_Lang_Data gle
  SectionEnd

  Section /o "Italian" SecLang_ita
    AddSize 2580
    !insertmacro Download_Lang_Data ita
  SectionEnd

  Section /o "Italian (Old)" SecLang_ita_old
    AddSize 3130
    !insertmacro Download_Lang_Data ita_old
  SectionEnd

  Section /o "Japanese" SecLang_jpn
    AddSize 2360
    !insertmacro Download_Lang_Data jpn
  SectionEnd

  Section /o "Japanese (vertical)" SecLang_jpn_vert
    AddSize 2900
    !insertmacro Download_Lang_Data jpn_vert
  SectionEnd

  Section /o "Javanese" SecLang_jav
    AddSize 2840
    !insertmacro Download_Lang_Data jav
  SectionEnd

  Section /o "Kannada" SecLang_kan
    AddSize 3440
    !insertmacro Download_Lang_Data kan
  SectionEnd

  Section /o "Kazakh" SecLang_kaz
    AddSize 4520
    !insertmacro Download_Lang_Data kaz
  SectionEnd

  Section /o "Kirghiz" SecLang_kir
    AddSize 9470
    !insertmacro Download_Lang_Data kir
  SectionEnd

  Section /o "Korean" SecLang_kor
    AddSize 1600
    !insertmacro Download_Lang_Data kor
  SectionEnd

  Section /o "Kurdish (Kurmanji)" SecLang_kmr
    AddSize 3400
    !insertmacro Download_Lang_Data kmr
  SectionEnd

  Section /o "Lao" SecLang_lao
    AddSize 6090
    !insertmacro Download_Lang_Data lao
  SectionEnd

  Section /o "Latin" SecLang_lat
    AddSize 3040
    !insertmacro Download_Lang_Data lat
  SectionEnd

  Section /o "Latvian" SecLang_lav
    AddSize 2590
    !insertmacro Download_Lang_Data lav
  SectionEnd

  Section /o "Lithuanian" SecLang_lit
    AddSize 3010
    !insertmacro Download_Lang_Data lit
  SectionEnd

  Section /o "Luxembourgish" SecLang_ltz
    AddSize 2490
    !insertmacro Download_Lang_Data ltz
  SectionEnd

  Section /o "Macedonian" SecLang_mkd
    AddSize 1530
    !insertmacro Download_Lang_Data mkd
  SectionEnd

  Section /o "Malay" SecLang_msa
    AddSize 1670
    !insertmacro Download_Lang_Data msa
  SectionEnd

  Section /o "Malayalam" SecLang_mal
    AddSize 5030
    !insertmacro Download_Lang_Data mal
  SectionEnd

  Section /o "Maltese" SecLang_mlt
    AddSize 2200
    !insertmacro Download_Lang_Data mlt
  SectionEnd

  Section /o "Maori" SecLang_mri
    AddSize 843
    !insertmacro Download_Lang_Data mri
  SectionEnd

  Section /o "Marathi" SecLang_mar
    AddSize 2020
    !insertmacro Download_Lang_Data mar
  SectionEnd

  Section /o "Mongolian" SecLang_mon
    AddSize 2040
    !insertmacro Download_Lang_Data mon
  SectionEnd

  Section /o "Nepali" SecLang_nep
    AddSize 979
    !insertmacro Download_Lang_Data nep
  SectionEnd

  Section /o "Norwegian" SecLang_nor
    AddSize 3440
    !insertmacro Download_Lang_Data nor
  SectionEnd

  Section /o "Occitan (post 1500)" SecLang_oci
    AddSize 6030
    !insertmacro Download_Lang_Data oci
  SectionEnd

  Section /o "Oriya" SecLang_ori
    AddSize 1410
    !insertmacro Download_Lang_Data ori
  SectionEnd

  Section /o "Panjabi / Punjabi" SecLang_pan
    AddSize 4860
    !insertmacro Download_Lang_Data pan
  SectionEnd

  Section /o "Persian" SecLang_fas
    AddSize 421
    !insertmacro Download_Lang_Data fas
  SectionEnd

  Section /o "Polish" SecLang_pol
    AddSize 4540
    !insertmacro Download_Lang_Data pol
  SectionEnd

  Section /o "Portuguese" SecLang_por
    AddSize 1890
    !insertmacro Download_Lang_Data por
  SectionEnd

  Section /o "Pushto / Pashto" SecLang_pus
    AddSize 1690
    !insertmacro Download_Lang_Data pus
  SectionEnd

  Section /o "Quechua" SecLang_que
    AddSize 4790
    !insertmacro Download_Lang_Data que
  SectionEnd

  Section /o "Romanian" SecLang_ron
    AddSize 2270
    !insertmacro Download_Lang_Data ron
  SectionEnd

  Section /o "Russian" SecLang_rus
    AddSize 3680
    !insertmacro Download_Lang_Data rus
  SectionEnd

  Section /o "Sanskrit" SecLang_san
    AddSize 1180
    !insertmacro Download_Lang_Data san
  SectionEnd

  Section /o "Serbian" SecLang_srp
    AddSize 2050
    !insertmacro Download_Lang_Data srp
  SectionEnd

  Section /o "Serbian (Latin)" SecLang_srp_latn
    AddSize 3130
    !insertmacro Download_Lang_Data srp_latn
  SectionEnd

  Section /o "Sindhi" SecLang_snd
    AddSize 1620
    !insertmacro Download_Lang_Data snd
  SectionEnd

  Section /o "Sinhala / Sinhalese" SecLang_sin
    AddSize 1650
    !insertmacro Download_Lang_Data sin
  SectionEnd

  Section /o "Slovak" SecLang_slk
    AddSize 4220
    !insertmacro Download_Lang_Data slk
  SectionEnd

  Section /o "Slovenian" SecLang_slv
    AddSize 2860
    !insertmacro Download_Lang_Data slv
  SectionEnd

  Section /o "Spanish" SecLang_spa
    AddSize 2190
    !insertmacro Download_Lang_Data spa
  SectionEnd

  Section /o "Spanish (Old)" SecLang_spa_old
    AddSize 2760
    !insertmacro Download_Lang_Data spa_old
  SectionEnd

  Section /o "Sundanese" SecLang_sun
    AddSize 1310
    !insertmacro Download_Lang_Data sun
  SectionEnd

  Section /o "Swahili" SecLang_swa
    AddSize 2070
    !insertmacro Download_Lang_Data swa
  SectionEnd

  Section /o "Swedish" SecLang_swe
    AddSize 3970
    !insertmacro Download_Lang_Data swe
  SectionEnd

  Section /o "Syriac" SecLang_syr
    AddSize 2100
    !insertmacro Download_Lang_Data syr
  SectionEnd

  Section /o "Tajik" SecLang_tgk
    AddSize 2480
    !insertmacro Download_Lang_Data tgk
  SectionEnd

 Section /o "Tamil" SecLang_tam
    AddSize 3090
    !insertmacro Download_Lang_Data tam
  SectionEnd

  Section /o "Tatar" SecLang_tat
    AddSize 1020
    !insertmacro Download_Lang_Data tat
  SectionEnd

  Section /o "Telugu" SecLang_tel
    AddSize 2640
    !insertmacro Download_Lang_Data tel
  SectionEnd

  Section /o "Thai" SecLang_tha
    AddSize 1020
    !insertmacro Download_Lang_Data tha
  SectionEnd

  Section /o "Tibetan" SecLang_bod
    AddSize 1880
    !insertmacro Download_Lang_Data bod
  SectionEnd

  Section /o "Tigrinya" SecLang_tir
    AddSize 370
    !insertmacro Download_Lang_Data tir
  SectionEnd

 Section /o "Tonga" SecLang_ton
    AddSize 925
    !insertmacro Download_Lang_Data ton
  SectionEnd

  Section /o "Turkish" SecLang_tur
    AddSize 4240
    !insertmacro Download_Lang_Data tur
  SectionEnd

  Section /o "Uighur" SecLang_uig
    AddSize 2660
    !insertmacro Download_Lang_Data uig
  SectionEnd

  Section /o "Ukrainian" SecLang_ukr
    AddSize 3650
    !insertmacro Download_Lang_Data ukr
  SectionEnd

  Section /o "Urdu" SecLang_urd
    AddSize 1330
    !insertmacro Download_Lang_Data urd
  SectionEnd

  Section /o "Uzbek" SecLang_uzb
    AddSize 6170
    !insertmacro Download_Lang_Data uzb
  SectionEnd

  Section /o "Uzbek (Cyrillic)" SecLang_uzb_cyrl
    AddSize 1490
    !insertmacro Download_Lang_Data uzb_cyrl
  SectionEnd

  Section /o "Vietnamese" SecLang_vie
    AddSize 519
    !insertmacro Download_Lang_Data vie
  SectionEnd

  Section /o "Welsh" SecLang_cym
    AddSize 2110
    !insertmacro Download_Lang_Data cym
  SectionEnd

  Section /o "Yiddish" SecLang_yid
    AddSize 533
    !insertmacro Download_Lang_Data yid
  SectionEnd

  Section /o "Yoruba" SecLang_yor
    AddSize 941
    !insertmacro Download_Lang_Data yor
  SectionEnd

SectionGroupEnd

; Download the language and script files which were requested on the
; command line (/LANGUAGES=deu,por,script/Latin).
Section -CmdLineLanguages SecCmdLineLangs
  ${GetParameters} $R0
  ClearErrors
  ${GetOptions} $R0 "/LANGUAGES=" $R1
  ${IfNot} ${Errors}
    ${DoWhile} $R1 != ""
      ; Move the first name of the list from $R1 to $R2.
      StrCpy $R2 ""
      ${Do}
        StrCpy $R3 $R1 1
        StrCpy $R1 $R1 "" 1
        ${If} $R3 == ","
        ${OrIf} $R3 == ""
          ${ExitDo}
        ${EndIf}
        StrCpy $R2 "$R2$R3"
      ${Loop}
      ${If} $R2 != ""
        Call DownloadCmdLineLang
      ${EndIf}
    ${Loop}
  ${EndIf}
SectionEnd

;--------------------------------
;Descriptions
  ; At first we need to localize installer for languages which supports well in tesseract: Eng, Spa, Ger, Ita, Dutch + Russian (it is authors native language)
  ;Language strings
  LangString DESC_SEC0001 ${LANG_RUSSIAN} "Установочные файлы."
  ;LangString DESC_SecHelp ${LANG_RUSSIAN} "Справочная информация."
  LangString DESC_SecCS    ${LANG_RUSSIAN} "Добавить ярлыки в меню Пуск"

  LangString DESC_SEC0001 ${LANG_ENGLISH} "Installation files."
  ;LangString DESC_SecHelp ${LANG_ENGLISH} "Help information."
  LangString DESC_SecScrollView ${LANG_ENGLISH} "Extracts the Java-based ScrollView JAR files, which are used primarily by developers for debugging OCR results."
  LangString DESC_SecTr ${LANG_ENGLISH} "Deploys the additional executables required for users who require training on custom Tesseract OCR models."
  LangString DESC_SecCS ${LANG_ENGLISH} "Add shortcuts to Start menu."
  LangString DESC_SecGrp_LD ${LANG_ENGLISH} "Deploys the foundational English language pack and the Orientation and Script Detection (OSD) module."
  LangString DESC_SecGrp_ASD ${LANG_ENGLISH} "An optional group of sections that download script-level data files."
  LangString DESC_SecGrp_ALD ${LANG_ENGLISH} "An optional group containing dozens of specific language packs."
  LangString DESC_SecAddEnvPath ${LANG_ENGLISH} "Allows running Tesseract from any command prompt."

  LangString DESC_SEC0001 ${LANG_FRENCH} "Fichier d'installation."
  ;LangString DESC_SecHelp ${LANG_FRENCH} "Aide."
  LangString DESC_SecCS   ${LANG_FRENCH} "Ajouter des raccourcis vers le menu démarrer."

  LangString DESC_SEC0001 ${LANG_GERMAN} "Dateien für die Installation."
 ;LangString DESC_SecHelp ${LANG_GERMAN} "Hilfe."
  LangString DESC_SecCS   ${LANG_GERMAN} "Einträge im Startmenü hinzufügen."

  LangString DESC_SEC0001 ${LANG_ITALIAN} "File di installazione."
  ;LangString DESC_SecHelp ${LANG_ITALIAN} "Guida di informazioni."
  LangString DESC_SecCS    ${LANG_ITALIAN} "Aggiungere collegamenti al menu Start."

  LangString DESC_SEC0001 ${LANG_PORTUGUESE} "Arquivos de instalação."
  ;LangString DESC_SecHelp ${LANG_PORTUGUESE} "Informação de ajuda."
  LangString DESC_SecScrollView ${LANG_PORTUGUESE} "Extrai os arquivos JAR do ScrollView baseados em Java, que são usados ​​principalmente por desenvolvedores."
  LangString DESC_SecTr ${LANG_PORTUGUESE} "Instala os executáveis ​​adicionais necessários para usuários que precisam treinar modelos OCR."
  LangString DESC_SecCS ${LANG_PORTUGUESE} "Adiciona atalhos ao Menu iniciar."
  LangString DESC_SecGrp_LD ${LANG_PORTUGUESE} "Instala o pacote básico de idioma inglês e o módulo de Orientação e Detecção de Roteiro (OSD)."
  LangString DESC_SecGrp_ASD ${LANG_PORTUGUESE} "Um grupo opcional de seções que baixam arquivos de dados em nível de script."
  LangString DESC_SecGrp_ALD ${LANG_PORTUGUESE} "Um grupo opcional contendo dezenas de pacotes de idiomas específicos."

  LangString DESC_SEC0001 ${LANG_SLOVAK} "Súbory inštalácie."
  ;LangString DESC_SecHelp ${LANG_SLOVAK} "Pomocné informácie."
  LangString DESC_SecCS    ${LANG_SLOVAK} "Pridať odkaz do Start menu."

  LangString DESC_SEC0001 ${LANG_SPANISH} "Los archivos de instalación."
  ;LangString DESC_SecHelp ${LANG_SPANISH} "Información de ayuda."
  LangString DESC_SecCS    ${LANG_SPANISH} "Ańadir accesos directos al menú Inicio."

  LangString DESC_SEC0001 ${LANG_SPANISHINTERNATIONAL} "Los archivos de instalación."
  ;LangString DESC_SecHelp ${LANG_SPANISHINTERNATIONAL} "Información de ayuda."
  LangString DESC_SecCS    ${LANG_SPANISHINTERNATIONAL} "Ańadir accesos directos al menú Inicio."

  ;Assign language strings to sections
  !insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
    !insertmacro MUI_DESCRIPTION_TEXT ${SEC0001} $(DESC_SEC0001)
    !insertmacro MUI_DESCRIPTION_TEXT ${SecScrollView} $(DESC_SecScrollView)
    !insertmacro MUI_DESCRIPTION_TEXT ${SecTr} $(DESC_SecTr)
    !insertmacro MUI_DESCRIPTION_TEXT ${SecCS} $(DESC_SecCS)
    !insertmacro MUI_DESCRIPTION_TEXT ${SecGrp_LD} $(DESC_SecGrp_LD)
    !insertmacro MUI_DESCRIPTION_TEXT ${SecGrp_ASD} $(DESC_SecGrp_ASD)
    !insertmacro MUI_DESCRIPTION_TEXT ${SecGrp_ALD} $(DESC_SecGrp_ALD)
  !insertmacro MUI_FUNCTION_DESCRIPTION_END

;--------------------------------
;Uninstaller Section

;Section /o -un.Main UNSEC0000
Section -un.Main UNSEC0000
!ifdef W64
  SetRegView 64
!endif
  DetailPrint "Removing everything"
  ; The shortcuts and the registry keys can belong to another installation
  ; if this one is not the registered one. Then only remove the files.
  ${If} $UninstallRegistered == 1
    Delete "$SMPROGRAMS\${PRODUCT_NAME}\*.*"
    RMDir  "$SMPROGRAMS\${PRODUCT_NAME}"
    DetailPrint "Removing registry info"
    ; SHCTX is HKLM or HKCU, see un.onInit.
    DeleteRegKey SHCTX "${REGKEY}"
    SendMessage ${HWND_BROADCAST} ${WM_WININICHANGE} 0 "STR:Environment" /TIMEOUT=1000

    # remove the Add/Remove information
    DeleteRegKey SHCTX "${UNINST_KEY}"
  ${EndIf}
  Delete "${UNINST_EXE}"
  Delete "$INSTDIR\*.dll"
  Delete "$INSTDIR\*.exe"
  Delete "$INSTDIR\*.html"
  Delete "$INSTDIR\doc\AUTHORS"
  Delete "$INSTDIR\doc\LICENSE"
  Delete "$INSTDIR\doc\README.md"
  Delete "$INSTDIR\doc\sbom.spdx.json"
  RMDir "$INSTDIR\doc"
  RMDir /r "$INSTDIR\tessdata"
  RMDir "$INSTDIR"
SectionEnd

Function PageReinstall
  ; This page has no dialog. It follows the page which selects the install
  ; mode, so the installation which is replaced is known here.
  Call UninstallOldVersion
FunctionEnd

Function PageLeaveReinstall

FunctionEnd

; MultiUser.nsh calls this function when it has selected an install mode
; (at the start of the installer and on the page for the install mode).
Function InstallModeSelected
!ifdef W64
  SetRegView 64
!endif
  ; Older installers registered an installation for the current user in
  ; HKLM. MultiUser.nsh takes the directory for all users from there, but
  ; an installation for all users must not use the directory of a user.
  StrCmp $MultiUser.InstallMode "AllUsers" 0 InstallModeSelectedEnd
  Push $R0
  ReadRegStr $R0 HKLM "${REGKEY}" "Mode"
  StrCmp $R0 "CurrentUser" 0 +2
!ifdef W64
    StrCpy $INSTDIR "$PROGRAMFILES64\${MULTIUSER_INSTALLMODE_INSTDIR}"
!else
    StrCpy $INSTDIR "$PROGRAMFILES\${MULTIUSER_INSTALLMODE_INSTDIR}"
!endif
  Pop $R0
  InstallModeSelectedEnd:
  ; MultiUser.nsh has set $INSTDIR to the default for the install mode or
  ; to the directory of the installed version. A directory from the
  ; command line has priority.
  StrCmp $CmdLineInstDir "" +2
    StrCpy $INSTDIR $CmdLineInstDir
FunctionEnd

; Offer to uninstall an installed version before the new one is installed.
; An installation for all users and an installation for the current user can
; exist at the same time. Only the one of the selected install mode is
; replaced, so only that one is uninstalled.
Function UninstallOldVersion
!ifdef W64
  SetRegView 64
!endif
  ; Ask only once for each install mode.
  StrCmp $ReinstallCheckedMode $MultiUser.InstallMode 0 +2
    Return
  StrCpy $ReinstallCheckedMode $MultiUser.InstallMode
  ; is tesseract already installed?
  ${If} $MultiUser.InstallMode == "AllUsers"
    ; This includes an installation for the current user which an older
    ; installer registered in HKLM (Mode is CurrentUser): the new
    ; installation replaces its registry entries.
    StrCpy $OLD_KEY HKLM
    ReadRegStr $R0 HKLM "${REGKEY}" "CurrentVersion"
  ${Else}
    StrCpy $OLD_KEY HKCU
    ReadRegStr $R0 HKCU "${REGKEY}" "CurrentVersion"
    ${If} $R0 == ""
      ; Older installers wrote the registry entries of an installation for
      ; the current user to HKLM.
      ReadRegStr $R1 HKLM "${REGKEY}" "Mode"
      ${If} $R1 == "CurrentUser"
        StrCpy $OLD_KEY HKLM
        ReadRegStr $R0 HKLM "${REGKEY}" "CurrentVersion"
      ${EndIf}
    ${EndIf}
  ${EndIf}
  StrCmp $R0 "" 0 +2
    Return
  ; $R2 is the directory of the installed version. It can be different
  ; from $INSTDIR, which is the default for the current install mode.
  ; $R4 is the install mode of the installed version.
  ${If} $OLD_KEY == "HKLM"
    ReadRegStr $R1 HKLM "${UNINST_KEY}" "UninstallString"
    ReadRegStr $R2 HKLM "${REGKEY}" "InstallDir"
    ReadRegStr $R4 HKLM "${REGKEY}" "Mode"
  ${Else}
    ReadRegStr $R1 HKCU "${UNINST_KEY}" "UninstallString"
    ReadRegStr $R2 HKCU "${REGKEY}" "InstallDir"
    ReadRegStr $R4 HKCU "${REGKEY}" "Mode"
  ${EndIf}
  StrCmp $R2 "" 0 +2
    StrCpy $R2 $INSTDIR
  MessageBox MB_YESNO|MB_ICONEXCLAMATION \
    "Tesseract-ocr version $R0 is installed (in $OLD_KEY)! Do you want to uninstall it first?$\nUninstall will delete all files in '$R2'!" \
     /SD IDYES IDNO SkipUnInstall
  ; Older installers wrote the uninstaller without quotes.
  StrCpy $R3 $R1 1
  StrCmp $R3 '"' 0 +3
    StrCpy $R1 $R1 "" 1
    StrCpy $R1 $R1 -1
  ; A silent installer must not show the dialogs of the uninstaller.
  StrCpy $R3 ""
  IfSilent 0 +2
    StrCpy $R3 " /S"
  ; Tell the uninstaller the mode of its installation. The uninstaller of
  ; an older installer would otherwise take it from the privileges and
  ; from the registry, where it can find the other installation, and
  ; remove the shortcuts of that one.
  StrCmp $R4 "AllUsers" 0 +2
    StrCpy $R3 "$R3 /AllUsers"
  StrCmp $R4 "CurrentUser" 0 +2
    StrCpy $R3 "$R3 /CurrentUser"
  ; ExecWait does not set $0 if it cannot start the uninstaller.
  StrCpy $0 1
  ExecWait '"$R1"$R3 _?=$R2' $0
  ; Check if unstaller finished ok. If yes, then try to remove it from installer.
  ${If} $0 == 0
    ; The old uninstaller was run in its directory (_?=) and therefore
    ; could not remove itself and that directory.
    Delete "$R2\tesseract-uninstall.exe"
    RMDir "$R2"
    ${If} $OLD_KEY == "HKLM"
      DeleteRegKey HKLM "${REGKEY}"
    ${Else}
      DeleteRegKey HKCU "${REGKEY}"
    ${EndIf}
  ${Else}
    MessageBox MB_OK "Uninstaller failed:\n$0\n\nYou need to remove program manually." /SD IDOK
  ${EndIf}
  SkipUnInstall:
FunctionEnd

; Test whether the string $R5 contains the string $R6 (ignoring case).
; The result in $R7 is 1 or 0. This also changes $R8 and $R9.
Function StrContains
  StrLen $R8 $R6
  StrCpy $R9 0
  ${Do}
    StrCpy $R7 $R5 $R8 $R9
    ${If} $R7 == ""
      ; End of $R5.
      StrCpy $R7 0
      Return
    ${EndIf}
    ${If} $R7 == $R6
      StrCpy $R7 1
      Return
    ${EndIf}
    IntOp $R9 $R9 + 1
  ${Loop}
FunctionEnd

; Download the language file with the name in $R2 (from the command line)
; unless one of the sections already did that.
; This changes $0, $R3 and the variables of StrContains.
Function DownloadCmdLineLang
  ; The name is part of a URL and of a filename. Accept only letters,
  ; digits, "_", "-" and "/" (for names like script/Latin).
  StrCpy $R5 "abcdefghijklmnopqrstuvwxyz0123456789_-/"
  StrCpy $R3 0
  ${Do}
    StrCpy $R6 $R2 1 $R3
    ${If} $R6 == ""
      ${ExitDo}
    ${EndIf}
    Call StrContains
    ${If} $R7 == 0
      DetailPrint "Invalid name of language file: $R2"
      MessageBox MB_OK|MB_ICONEXCLAMATION \
        "Invalid name '$R2' in /LANGUAGES. Click OK to continue." /SD IDOK
      Return
    ${EndIf}
    IntOp $R3 $R3 + 1
  ${Loop}
  StrCpy $R5 ",$DownloadedLangs"
  StrCpy $R6 ",$R2,"
  Call StrContains
  ${If} $R7 == 0
    !insertmacro Download_Lang_Data $R2
  ${EndIf}
FunctionEnd

Function .onInit
!ifdef W64
  SetRegView 64
!endif
  Call PreventMultipleInstances
  ; $INSTDIR is empty here unless the command line has /D=directory.
  StrCpy $CmdLineInstDir $INSTDIR
  !insertmacro MUI_LANGDLL_DISPLAY
  ;RequestExecutionLevel admin
  !insertmacro MULTIUSER_INIT

  ; A silent installer shows no pages, so the install mode is final here.
  ; Otherwise PageReinstall does this after the install mode was selected.
  IfSilent 0 +2
    Call UninstallOldVersion
    ;InitPluginsDir
    ;File /oname=$PLUGINSDIR\splash.bmp "${NSISDIR}\Contrib\Graphics\Header\nsis.bmp"
    ;File /oname=$PLUGINSDIR\splash.bmp "new.bmp"
    ;advsplash::show 1000 600 400 -1 $PLUGINSDIR\splash
    ;Pop $0          ; $0 has '1' if the user closed the splash screen early,
                    ; '0' if everything closed normal, and '-1' if some error occurred.
    ;IfFileExists $INSTDIR\loadmain.exe PathGood
  ;done:
    ; Make selection based on System language ID
    System::Call 'kernel32::GetSystemDefaultLangID() i .r0'
    IntOp $0 $0 & 0xFFFF ; Mask the value to 16 bits to ensure only the LANGID is kept
    ; $1 is the primary language ID (the lower 10 bits of the LANGID). It
    ; is the same for all regions, for example for German (Germany),
    ; German (Austria) and German (Switzerland).
    IntOp $1 $0 & 0x3FF
    ; The values are from [MS-LCID], Windows Language Code Identifier
    ; (LCID) Reference.
    ; Some languages share a primary language ID and need the LANGID.
    StrCmp $0 "1028" Chinese_tra ; zh-TW
    StrCmp $0 "3076" Chinese_tra ; zh-HK
    StrCmp $0 "5124" Chinese_tra ; zh-MO
    StrCmp $1 "4" Chinese_sim    ; zh-CN, zh-SG
    StrCmp $0 "1050" Croatian    ; hr-HR
    StrCmp $0 "4122" Croatian    ; hr-BA
    StrCmp $0 "5146" Bosnian     ; bs-Latn-BA
    StrCmp $0 "8218" Bosnian     ; bs-Cyrl-BA
    StrCmp $1 "26" Serbian       ; all other LANGIDs are Serbian
    StrCmp $1 "54" Afrikaans
    StrCmp $1 "28" Albanian
    StrCmp $1 "1" Arabic
    StrCmp $1 "44" Azerbaijani
    StrCmp $1 "45" Basque
    StrCmp $1 "35" Belarusian
    StrCmp $1 "69" Bengali
    StrCmp $1 "2" Bulgarian
    StrCmp $1 "3" Catalan
    StrCmp $1 "92" Cherokee
    StrCmp $1 "5" Czech
    StrCmp $1 "6" Danish
    StrCmp $1 "19" Dutch
    StrCmp $1 "37" Estonian
    StrCmp $1 "7" German
    StrCmp $1 "8" Greek
    StrCmp $1 "11" Finnish
    StrCmp $1 "12" French
    StrCmp $1 "13" Hebrew
    StrCmp $1 "57" Hindi
    StrCmp $1 "14" Hungarian
    StrCmp $1 "15" Icelandic
    StrCmp $1 "33" Indonesian
    StrCmp $1 "16" Italian
    StrCmp $1 "17" Japanese
    StrCmp $1 "75" Kannada
    StrCmp $1 "18" Korean
    StrCmp $1 "38" Latvian
    StrCmp $1 "39" Lithuanian
    StrCmp $1 "47" Macedonian
    StrCmp $1 "76" Malayalam
    StrCmp $1 "62" Malay
    StrCmp $1 "58" Maltese
    StrCmp $1 "20" Norwegian
    StrCmp $1 "21" Polish
    StrCmp $1 "22" Portuguese
    StrCmp $1 "24" Romanian
    StrCmp $1 "25" Russian
    StrCmp $1 "27" Slovak
    StrCmp $1 "36" Slovenian
    StrCmp $1 "10" Spanish
    StrCmp $1 "65" Swahili
    StrCmp $1 "29" Swedish
    StrCmp $1 "73" Tamil
    StrCmp $1 "74" Telugu
    StrCmp $1 "30" Thai
    StrCmp $1 "31" Turkish
    StrCmp $1 "34" Ukrainian
    StrCmp $1 "42" Vietnamese

    Goto lang_end

    Afrikaans: !insertmacro SelectSection ${SecLang_afr}
            Goto lang_end
    Albanian: !insertmacro SelectSection ${SecLang_sqi}
            Goto lang_end
    Arabic: !insertmacro SelectSection ${SecLang_ara}
            Goto lang_end
    ;Assamese: !insertmacro SelectSection ${SecLang_asm}
    ;        Goto lang_end
    Azerbaijani: !insertmacro SelectSection ${SecLang_aze}
            Goto lang_end
    Basque: !insertmacro SelectSection ${SecLang_eus}
            Goto lang_end
    Belarusian: !insertmacro SelectSection ${SecLang_bel}
            Goto lang_end
    Bengali: !insertmacro SelectSection ${SecLang_ben}
            Goto lang_end
    Bosnian: !insertmacro SelectSection ${SecLang_bos}
            Goto lang_end
    Bulgarian: !insertmacro SelectSection ${SecLang_bul}
            Goto lang_end
    Catalan: !insertmacro SelectSection ${SecLang_cat}
            Goto lang_end
    Cherokee: !insertmacro SelectSection ${SecLang_chr}
            Goto lang_end
    Chinese_tra: !insertmacro SelectSection ${SecLang_chi_tra}
            Goto lang_end
    Chinese_sim: !insertmacro SelectSection ${SecLang_chi_sim}
            Goto lang_end
    Croatian: !insertmacro SelectSection ${SecLang_hrv}
            Goto lang_end
    Czech: !insertmacro SelectSection ${SecLang_ces}
            Goto lang_end
    Danish: !insertmacro SelectSection ${SecLang_dan}
            Goto lang_end
    Dutch: !insertmacro SelectSection ${SecLang_nld}
            Goto lang_end
    Estonian: !insertmacro SelectSection ${SecLang_est}
            Goto lang_end
    German: !insertmacro SelectSection ${SecLang_deu}
            Goto lang_end
    Greek: !insertmacro SelectSection ${SecLang_ell}
            !insertmacro SelectSection ${SecLang_grc}
            Goto lang_end
    Finnish: !insertmacro SelectSection ${SecLang_fin}
            Goto lang_end
    French: !insertmacro SelectSection ${SecLang_fra}
            Goto lang_end
    Hebrew: !insertmacro SelectSection ${SecLang_heb}
            ;!insertmacro SelectSection ${SecLang_heb_com}
            Goto lang_end
    Hungarian: !insertmacro SelectSection ${SecLang_hun}
            Goto lang_end
    Hindi: !insertmacro SelectSection ${SecLang_hin}
            Goto lang_end
    Icelandic: !insertmacro SelectSection ${SecLang_isl}
            Goto lang_end
    Indonesian: !insertmacro SelectSection ${SecLang_ind}
            Goto lang_end
    Italian: !insertmacro SelectSection ${SecLang_ita}
            !insertmacro SelectSection ${SecLang_ita_old}
            Goto lang_end
    Japanese: !insertmacro SelectSection ${SecLang_jpn}
            Goto lang_end
    Kannada: !insertmacro SelectSection ${SecLang_kan}
            Goto lang_end
    Korean: !insertmacro SelectSection ${SecLang_kor}
            Goto lang_end
    Latvian: !insertmacro SelectSection ${SecLang_lav}
            Goto lang_end
    Lithuanian: !insertmacro SelectSection ${SecLang_lit}
            Goto lang_end
    Macedonian: !insertmacro SelectSection ${SecLang_mkd}
            Goto lang_end
    Malayalam: !insertmacro SelectSection ${SecLang_mal}
            Goto lang_end
    Malay: !insertmacro SelectSection ${SecLang_msa}
            Goto lang_end
    Maltese: !insertmacro SelectSection ${SecLang_mlt}
            Goto lang_end
    Norwegian: !insertmacro SelectSection ${SecLang_nor}
            Goto lang_end
    Polish: !insertmacro SelectSection ${SecLang_pol}
            Goto lang_end
    Portuguese: !insertmacro SelectSection ${SecLang_por}
            Goto lang_end
    Romanian: !insertmacro SelectSection ${SecLang_ron}
            Goto lang_end
    Russian: !insertmacro SelectSection ${SecLang_rus}
            Goto lang_end
    Slovak: !insertmacro SelectSection ${SecLang_slk}
            Goto lang_end
    Slovenian: !insertmacro SelectSection ${SecLang_slv}
            Goto lang_end
    Spanish: !insertmacro SelectSection ${SecLang_spa}
            !insertmacro SelectSection ${SecLang_spa_old}
            Goto lang_end
    Serbian: !insertmacro SelectSection ${SecLang_srp}
            Goto lang_end
    Swahili: !insertmacro SelectSection ${SecLang_swa}
            Goto lang_end
    Swedish: !insertmacro SelectSection ${SecLang_swe}
            Goto lang_end
    Tamil: !insertmacro SelectSection ${SecLang_tam}
            Goto lang_end
    Telugu: !insertmacro SelectSection ${SecLang_tel}
            Goto lang_end
    Thai: !insertmacro SelectSection ${SecLang_tha}
            Goto lang_end
    Turkish: !insertmacro SelectSection ${SecLang_tur}
            Goto lang_end
    Ukrainian: !insertmacro SelectSection ${SecLang_ukr}
            Goto lang_end
    Vietnamese: !insertmacro SelectSection ${SecLang_vie}

    lang_end:
FunctionEnd

Function un.onInit
!ifdef W64
  SetRegView 64
!endif
  !insertmacro MUI_LANGDLL_DISPLAY
  ; MULTIUSER_UNINIT sets $INSTDIR to the directory in the registry for the
  ; mode which it selects. That can be another installation than the one
  ; which this uninstaller belongs to, so restore the directory.
  Push $INSTDIR
  !insertmacro MULTIUSER_UNINIT
  Pop $INSTDIR
  ; An installation for all users and an installation for the current user
  ; can exist at the same time. Select the mode of the installation which
  ; this uninstaller belongs to, so that it removes the right shortcuts and
  ; the right registry keys (SHCTX).
  ReadRegStr $R0 HKCU "${REGKEY}" "InstallDir"
  ReadRegStr $R1 HKLM "${REGKEY}" "InstallDir"
  StrCpy $UninstallRegistered 1
  ; The functions which select the mode set $INSTDIR from the registry
  ; value Path, too, so restore it again. A user can write that value in
  ; HKCU without administrator rights.
  Push $INSTDIR
  ${If} $R0 == $INSTDIR
    Call un.MultiUser.InstallMode.CurrentUser
  ${ElseIf} $R1 == $INSTDIR
    ; This does nothing without administrator rights. The uninstaller
    ; would then remove the shortcuts and the registry keys of an
    ; installation for the current user.
    Call un.MultiUser.InstallMode.AllUsers
    ${If} $MultiUser.InstallMode != "AllUsers"
      MessageBox MB_OK|MB_ICONSTOP \
        "Administrator rights are needed to uninstall the installation for all users in '$R1'." \
        /SD IDOK
      Abort
    ${EndIf}
  ${Else}
    ; This installation is not registered, for example because a newer
    ; one in another directory replaced the registry entries.
    StrCpy $UninstallRegistered 0
  ${EndIf}
  Pop $INSTDIR
  ;!insertmacro SELECT_UNSECTION Main ${UNSEC0000}
  ;!insertmacro MUI_UNGETLANGUAGE
FunctionEnd

Function .onInstFailed
  MessageBox MB_OK "Installation failed."
FunctionEnd

!ifdef SHOW_README
Function ShowReadme
  Exec '"wordpad" "doc\README.md"'
  ;BringToFront
FunctionEnd
!endif

; Prevent running multiple instances of the installer
Function PreventMultipleInstances
  Push $R0
  System::Call 'kernel32::CreateMutex(p 0, i 0, t "${PRODUCT_NAME}") p .r1 ?e'
  Pop $R0
  ; 183 is the Windows error code for ERROR_ALREADY_EXISTS
  StrCmp $R0 183 0 +4
    MessageBox MB_OK|MB_ICONEXCLAMATION "The installer is already running." /SD IDOK
    Pop $R0
    Abort
  Pop $R0
FunctionEnd
