; A tiny installer for tst_archives: compiled by make_nsis_samples.py with each
; compressor, solid and not, ANSI and Unicode. It is never run.
!ifndef OUT
  !define OUT "sample.exe"
!endif
!ifdef UNICODE_OFF
  Unicode false
!else
  Unicode true
!endif
OutFile "${OUT}"
Name "w+ sample"
InstallDir "$PROGRAMFILES\wplus-sample"
RequestExecutionLevel user
Page instfiles

Section "Main"
  SetOutPath "$INSTDIR"
  File "files\readme.txt"
  File "files\app.ini"
  SetOutPath "$INSTDIR\docs\Übersicht"
  File "files\manual.txt"
  SetOutPath "$APPDATA\wplus-sample"
  File "files\settings.json"
SectionEnd

Section "Again"
  ; The same file a second time: listed once.
  SetOutPath "$INSTDIR"
  File "files\readme.txt"
SectionEnd
