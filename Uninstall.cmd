@echo off
set "S=%~dp0install.ps1"
if not exist "%S%" (echo Extract the whole zip first, then run this file again.& pause & exit /b 1)
powershell -NoProfile -Command "Start-Process powershell -Verb RunAs -ArgumentList ('-NoProfile -ExecutionPolicy Bypass -NoExit -File \"{0}\" -Uninstall' -f $env:S)"
