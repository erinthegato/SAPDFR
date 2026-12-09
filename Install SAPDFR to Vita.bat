@echo off
rem One-click SAPDFR update for your PS Vita.
rem Start FTP in VitaShell (press SELECT) first.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\Install-SAPDFR.ps1" %*
pause
