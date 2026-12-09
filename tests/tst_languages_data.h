// Test data of tst_languages (kept out of the test file: moc cannot read every raw string).
#pragma once

#include <QByteArray>

namespace {

const QByteArray kNsisScript = R"(!include "LogicLib.nsh"
!macro Greet NAME
  DetailPrint "Hello ${NAME}"
  ${If} ${NAME} == "x"
    DetailPrint "x"
  ${EndIf}
!macroend

Function .onInit
  ${If} $0 == 1
    StrCpy $1 "one"
  ${EndIf}
  !ifdef DEBUG
    MessageBox MB_OK "debug"
    ; a comment with Function in it
    DetailPrint "/* not a comment */"
  !endif
FunctionEnd

Section "Main" SEC01
  SetOutPath "$INSTDIR"
  File "app.exe"
SectionEnd
)";

const QByteArray kOwnBatch = R"({"id": "batch", "name": "My Batch", "extensions": ["bat"]})";
const QByteArray kBrokenLanguage = R"({"id": "x", "rules": [{"match": "(", "kind": "keyword"}]})";

// Unknown variables: each script uses two that are never set.
const QByteArray kBatchVariables = R"(@echo off
setlocal EnableDelayedExpansion
set name=World
set /a count=0
set "target=%~dp0out"
:: %commented% is not checked
echo Hello %name% from %USERNAME%
echo %unknown% !count! !missing!
for %%f in (*.txt) do echo %%f
call :greet
goto :eof
:greet
echo %target%
)";

const QByteArray kPowerShellVariables = R"(param(
    [string]$Path,
    $Force
)
$items = Get-ChildItem $Path
foreach ($item in $items) { Write-Host $item.Name $_ }
function Show-Thing($thing) { Write-Output "$thing $other" }
Write-Host $env:USERNAME $script:items $Missing
)";

const QByteArray kShellVariables = R"(#!/bin/bash
name="x"
for f in *.txt; do echo "$f"; done
read -r answer
echo "$name $answer $HOME ${undefined_var:-x} $missing"
greet() { local who=$1; echo "$who"; }
)";

const QByteArray kPhpClass = R"(<?php
class Greeter
{
    private $prefix = "Hi";
    private static $count = 0;

    public function __construct(private string $name)
    {
        $this->greeting = $this->prefix;
    }

    public function greet($who, int $times = 1): string
    {
        foreach ($this->items as $key => $value) {
            echo $key, $value;
        }
        self::$count++;
        return $this->greeting . $who . $times . $unknown;
    }
}
$g = new Greeter("x");
echo $g->greet($_GET['who']) . $missing;
)";

const QByteArray kNsisVariables = R"(Var Counter
Var /GLOBAL Name
Function .onInit
  StrCpy $Counter 1
  StrCpy $Name "$INSTDIR\$R0 $0"
  DetailPrint "$Unknown ${NSISDIR}"
FunctionEnd
)";

// Completion and signatures.
const QByteArray kCSharpClass = R"(namespace Demo
{
    public class Calc
    {
        private int total;

        public int Sum(int a, int b)
        {
            return a + b;
        }

        public void Run()
        {
            int count
        }
    }
}
)";

const QByteArray kPythonClass = R"(class Person:
    species = "human"

    def __init__(self, name):
        self.name = name

    def greet(self, other):
        return self.
)";

// Checks of scripts.
const QByteArray kBatchChecks = R"(@echo off
call :work
goto :finish
:work
mytool.exe /x
"%~dp0helper.cmd" run
cmd /c exit 0
missing-tool-xyz --help
choice /C YN /M "Go on?"
echo.
goto nowhere
exit /b
:finish
)";

const QByteArray kNsisChecks = R"(!addincludedir "inc"
!include "Own.nsh"
!include "Missing.nsh"
!macro Local a b
!macroend
Function .onInit
  IntCmp $0 5 done +2 lower
  StrCmp $1 "x" 0 done
  !insertmacro Local 1 2
  !insertmacro Local 1
  !insertmacro FromOwn x
  ${If} $0 == 5
  ${EndIf}
  ${If} $1 = "yes"
  ${EndIf}
  Goto nowhere
  done:
FunctionEnd
)";

} // namespace
