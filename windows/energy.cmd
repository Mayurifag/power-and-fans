@echo off
if not exist "%~dp0energy.c" goto launch
for /f "delims=" %%F in ('dir /b /a:-d /o:-d /t:w "%~dp0*"') do (
  if /i "%%F"=="energy.exe" goto launch
  if /i "%%F"=="energy.c" goto build
  if /i "%%F"=="build.cmd" goto build
)
:build
call "%~dp0build.cmd" || exit /b 1
:launch
"%~dp0energy.exe" %*
