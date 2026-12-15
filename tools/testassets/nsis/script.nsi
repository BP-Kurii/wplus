; The script sample for tst_archives' [NSIS].nsi test: compiled by NSIS 3 (makensis, also the
; Linux package) into assets-test/archives/nsis/script.exe, never run:
;   makensis -V2 -DOUT=<project>/assets-test/archives/nsis/script.exe tools/testassets/nsis/script.nsi
!ifndef OUT
  !define OUT "script.exe"
!endif
Unicode true
OutFile "${OUT}"
Name "w+ script sample"
InstallDir "$PROGRAMFILES\wplus-script"
RequestExecutionLevel user
Page directory "" "" DirLeave
Page instfiles
Var Counter

Function .onInit
  StrCpy $Counter 0
  ReadRegStr $0 HKLM "Software\wplus" "Path"
  StrCmp $0 "" done
    MessageBox MB_YESNO "Already installed in $0. Continue?" IDYES done
    Abort
  done:
FunctionEnd

Function DirLeave
  IfFileExists "$INSTDIR\wplus.exe" 0 +2
    MessageBox MB_OK "Found"
  StrLen $1 "$INSTDIR"
  IntCmp $1 3 short short long
  short:
    Abort "Too short"
  long:
FunctionEnd

Function CountUp
  IntOp $Counter $Counter + 1
  DetailPrint "Count: $Counter"
  Push $Counter
  Exch
  Pop $2
FunctionEnd

Section "Main" SecMain
  SetOutPath "$INSTDIR"
  File "files\script-readme.txt"
  WriteRegStr HKCU "Software\wplus" "Path" "$INSTDIR"
  WriteRegDWORD HKCU "Software\wplus" "Runs" 7
  CreateShortCut "$DESKTOP\w+.lnk" "$INSTDIR\wplus.exe"
  Call CountUp
  ExecWait '"$INSTDIR\setup.exe" /quiet' $1
  WriteINIStr "$INSTDIR\app.ini" "app" "lang" "de"
  ReadINIStr $3 "$INSTDIR\app.ini" "app" "lang"
  ClearErrors
  FileOpen $4 "$INSTDIR\log.txt" w
  IfErrors +3
    FileWrite $4 "installed$\r$\n"
    FileClose $4
  Rename "$INSTDIR\old.txt" "$INSTDIR\new.txt"
  CopyFiles "$INSTDIR\new.txt" "$TEMP"
  Delete "$TEMP\new.txt"
  ExpandEnvStrings $5 "%WINDIR%"
  Sleep 100
  ExecShell "open" "https://example.org"
  Goto +2
    Quit
  WriteUninstaller "$INSTDIR\uninstall.exe"
SectionEnd

Section "Uninstall"
  Delete "$INSTDIR\script-readme.txt"
  RMDir /r "$INSTDIR"
  DeleteRegValue HKCU "Software\wplus" "Runs"
  DeleteRegKey HKCU "Software\wplus"
SectionEnd
