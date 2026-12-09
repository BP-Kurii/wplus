@echo off
rem The release build is create_release.bat now; this name stays for old habits.
call "%~dp0create_release.bat" %*
exit /b %errorlevel%
