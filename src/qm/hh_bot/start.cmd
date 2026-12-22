@echo off
setlocal DisableDelayedExpansion
set "HH_EXE=%~dp0qm-hh-bot.exe"
set "HH_MAP=%~f1"
if not defined HH_MAP set /p "HH_MAP=Practice map (.map) path: "
if not defined HH_MAP exit /b 1
set "HH_ADDR="
set /p "HH_ADDR=Practice server [127.0.0.1:8303]: "
if not defined HH_ADDR set "HH_ADDR=127.0.0.1:8303"
setlocal EnableDelayedExpansion
"!HH_EXE!" "!HH_ADDR:"=!" "!HH_MAP:"=!"
if errorlevel 1 (
	echo Check the map, server address and password.
	pause
	exit /b 1
)
