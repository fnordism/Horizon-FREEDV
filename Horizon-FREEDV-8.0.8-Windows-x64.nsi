Unicode true
RequestExecutionLevel user
SetCompressor /SOLID zlib
Name "Horizon FREEDV"
OutFile "../outputs/Horizon-FREEDV-8.0.8-Windows-x64.exe"
InstallDir "$LOCALAPPDATA\Programs\Horizon FREEDV"
!ifndef HORIZON_UNINSTALL_KEY
!define HORIZON_UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Horizon FREEDV"
!endif
!ifndef HORIZON_SHORTCUT_DIR
!define HORIZON_SHORTCUT_DIR "$SMPROGRAMS\Horizon FREEDV"
!endif
InstallDirRegKey HKCU "${HORIZON_UNINSTALL_KEY}" "InstallLocation"

VIProductVersion "8.0.8.0"
VIFileVersion "8.0.8.0"
VIAddVersionKey /LANG=1033 "ProductName" "Horizon FREEDV"
VIAddVersionKey /LANG=1033 "FileDescription" "Horizon FREEDV Setup for Windows x64"
VIAddVersionKey /LANG=1033 "FileVersion" "8.0.8"
VIAddVersionKey /LANG=1033 "ProductVersion" "8.0.8"
VIAddVersionKey /LANG=1033 "LegalCopyright" "Horizon edition by HB9TIH Marco, based on FreeDV GUI"

!include "MUI2.nsh"
!include "FileFunc.nsh"
!define MUI_ICON "freedv-gui-3.0.0-dev1\contrib\horizon-freedv.ico"
!define MUI_LANGDLL_ALWAYSSHOW
!define MUI_LANGDLL_ALLLANGUAGES
!define MUI_LANGDLL_WINDOWTITLE "Horizon FREEDV Setup"
!define MUI_LANGDLL_INFO "Select the language for Setup and Horizon FREEDV."
!define MUI_WELCOMEPAGE_TITLE "$(HorizonWelcome)"
!define MUI_WELCOMEPAGE_TEXT "$(HorizonIntro)"
!define MUI_FINISHPAGE_RUN "$INSTDIR\bin\Horizon FREEDV.exe"
!define MUI_FINISHPAGE_TEXT "$(HorizonFinish)"
!define MUI_FINISHPAGE_RUN_TEXT "$(HorizonLaunch)"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Japanese"

LangString HorizonWelcome ${LANG_ENGLISH} "Welcome to Horizon FREEDV V8.0.8 Setup"
LangString HorizonWelcome ${LANG_JAPANESE} "Horizon FREEDV V8.0.8 のセットアップへようこそ"
LangString HorizonIntro ${LANG_ENGLISH} "Setup installs Horizon FREEDV and its required files in the folder you choose."
LangString HorizonIntro ${LANG_JAPANESE} "指定したフォルダーに Horizon FREEDV と必要なファイルをインストールします。"
LangString HorizonFinish ${LANG_ENGLISH} "Horizon FREEDV is ready. Open Start > Horizon FREEDV > Horizon FREEDV the next time you want to use it."
LangString HorizonFinish ${LANG_JAPANESE} "インストールが完了しました。次回はスタートメニューの Horizon FREEDV から起動してください。"
LangString HorizonLaunch ${LANG_ENGLISH} "Launch Horizon FREEDV"
LangString HorizonLaunch ${LANG_JAPANESE} "Horizon FREEDV を起動する"
LangString HorizonLocaleError ${LANG_ENGLISH} "Setup could not save the application language."
LangString HorizonLocaleError ${LANG_JAPANESE} "アプリの言語設定を保存できませんでした。"

Function .onInit
    SetShellVarContext current
    SetRegView 64
    StrCpy $LANGUAGE ${LANG_ENGLISH}
    FileOpen $2 "$INSTDIR\bin\horizon-language.txt" r
    IfErrors read_options
    FileRead $2 $3
    FileClose $2
    StrCmp $3 "ja" 0 read_options
    StrCpy $LANGUAGE ${LANG_JAPANESE}

    read_options:
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/LANG=" $1
    IfErrors choose_language
    StrCmp $1 "${LANG_ENGLISH}" select_english
    StrCmp $1 "${LANG_JAPANESE}" 0 done
    StrCpy $LANGUAGE ${LANG_JAPANESE}
    Goto done

    select_english:
    StrCpy $LANGUAGE ${LANG_ENGLISH}
    Goto done

    choose_language:
    IfSilent done
    !insertmacro MUI_LANGDLL_DISPLAY

    done:
FunctionEnd

Section
    SetOutPath "$INSTDIR"
    File /r "Horizon-FREEDV-8.0.8-stage\*.*"
    ClearErrors
    FileOpen $0 "$INSTDIR\bin\horizon-language.txt" w
    IfErrors language_error
    StrCmp $LANGUAGE "${LANG_JAPANESE}" write_japanese
    FileWrite $0 "en"
    Goto finish_language

    write_japanese:
    FileWrite $0 "ja"

    finish_language:
    FileClose $0
    IfErrors language_error
    Goto done

    language_error:
    MessageBox MB_OK|MB_ICONEXCLAMATION "$(HorizonLocaleError)" /SD IDOK
    SetErrorLevel 1
    Abort

    done:
    SetOutPath "$INSTDIR\bin"
    CreateDirectory "${HORIZON_SHORTCUT_DIR}"
    CreateShortCut "${HORIZON_SHORTCUT_DIR}\Horizon FREEDV.lnk" "$INSTDIR\bin\Horizon FREEDV.exe"
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    WriteRegStr HKCU "${HORIZON_UNINSTALL_KEY}" "DisplayName" "Horizon FREEDV"
    WriteRegStr HKCU "${HORIZON_UNINSTALL_KEY}" "DisplayVersion" "8.0.8"
    WriteRegStr HKCU "${HORIZON_UNINSTALL_KEY}" "Publisher" "HB9TIH Marco"
    WriteRegStr HKCU "${HORIZON_UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${HORIZON_UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\bin\Horizon FREEDV.exe"
    WriteRegStr HKCU "${HORIZON_UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegDWORD HKCU "${HORIZON_UNINSTALL_KEY}" "NoModify" 1
    WriteRegDWORD HKCU "${HORIZON_UNINSTALL_KEY}" "NoRepair" 1
SectionEnd

Function un.onInit
    SetShellVarContext current
    SetRegView 64
    FileOpen $0 "$INSTDIR\bin\horizon-language.txt" r
    IfErrors done
    FileRead $0 $1
    FileClose $0
    StrCmp $1 "ja" 0 done
    StrCpy $LANGUAGE ${LANG_JAPANESE}
    done:
FunctionEnd

Section "Uninstall"
    !include "Horizon-FREEDV-8.0.8-uninstall.nsh"
    Delete "$INSTDIR\bin\horizon-language.txt"
    RMDir "$INSTDIR\bin"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
    Delete "${HORIZON_SHORTCUT_DIR}\Horizon FREEDV.lnk"
    RMDir "${HORIZON_SHORTCUT_DIR}"
    DeleteRegKey HKCU "${HORIZON_UNINSTALL_KEY}"
SectionEnd
