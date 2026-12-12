@echo off
rem Start SHRED A BILLION first (or after - the injector waits), then run this.
cd /d "%~dp0"
build\injector.exe "ShredABillion.exe"
pause
