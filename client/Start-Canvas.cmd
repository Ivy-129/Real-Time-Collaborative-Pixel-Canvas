@echo off
cd /d "%~dp0"
wsl.exe -d Ubuntu-24.04 --exec make run
if errorlevel 1 pause
