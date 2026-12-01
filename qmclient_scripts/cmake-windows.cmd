:: 请抬头享受阳光｜日子很好 我很我---------致咩子
@echo off
setlocal

if "%~1"=="" goto usage

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSDEVCMD="

if exist "%VSWHERE%" (
	for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find Common7\Tools\VsDevCmd.bat`) do (
		set "VSDEVCMD=%%I"
	)
)

if not defined VSDEVCMD if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" set "VSDEVCMD=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat"
if not defined VSDEVCMD if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat" set "VSDEVCMD=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat"
if not defined VSDEVCMD if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\Professional\Common7\Tools\VsDevCmd.bat" set "VSDEVCMD=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\Professional\Common7\Tools\VsDevCmd.bat"
if not defined VSDEVCMD if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\Enterprise\Common7\Tools\VsDevCmd.bat" set "VSDEVCMD=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\Enterprise\Common7\Tools\VsDevCmd.bat"

if not defined VSDEVCMD (
	echo Failed to locate VsDevCmd.bat. Install Visual Studio 2022 with MSVC build tools.
	exit /b 1
)

set "FALLBACK_PYTHON="
if exist "%USERPROFILE%\scoop\apps\python\current\python.exe" set "FALLBACK_PYTHON=%USERPROFILE%\scoop\apps\python\current\python.exe"
if not defined FALLBACK_PYTHON if exist "D:\Scoop\apps\python\current\python.exe" set "FALLBACK_PYTHON=D:\Scoop\apps\python\current\python.exe"
:: 用 findstr 而不是 find：从 Git Bash 里调用 cmd.exe 时，PATH 里的 MSYS GNU find
:: 会抢在 Windows 的 find.exe 前面，把 /I 当路径去打开，于是这道「排除 Microsoft
:: Store 占位 python」的过滤整体失效（日志里那两行 find: '/T' 就是它）。
if not defined FALLBACK_PYTHON (
	for /f "delims=" %%I in ('where python 2^>nul') do (
		if not defined FALLBACK_PYTHON (
			echo %%~fI | findstr /I /C:"WindowsApps" >nul
			if errorlevel 1 set "FALLBACK_PYTHON=%%~fI"
		)
	)
)

rem Target arch defaults to x64. For a Windows ARM64 cross build set
rem QM_MSVC_ARCH=arm64 in the caller: same VsDevCmd, arm64 tools, x64 host.
if not defined QM_MSVC_ARCH set "QM_MSVC_ARCH=x64"
if /I not "%VSCMD_ARG_TGT_ARCH%"=="%QM_MSVC_ARCH%" (
	call "%VSDEVCMD%" -arch=%QM_MSVC_ARCH% -host_arch=x64 >nul
	if errorlevel 1 exit /b %errorlevel%
)

if defined VSINSTALLDIR (
	if exist "%VSINSTALLDIR%Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe" set "PATH=%VSINSTALLDIR%Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
)

set "CMAKE_EXE="
if exist "D:\Scoop\apps\cmake\current\bin\cmake.exe" set "CMAKE_EXE=D:\Scoop\apps\cmake\current\bin\cmake.exe"
if not defined CMAKE_EXE (
	for /f "delims=" %%I in ('where cmake.exe 2^>nul') do (
		if not defined CMAKE_EXE set "CMAKE_EXE=%%~fI"
	)
)
if not defined CMAKE_EXE (
	echo Failed to locate cmake.exe.
	exit /b 1
)

rem 目录锁覆盖依赖修复、构建和规则恢复，所有目标共用同一事务入口。
if defined FALLBACK_PYTHON goto run_with_python
call py.exe -3 "%~dp0cmake_windows.py" "%CMAKE_EXE%" %*
exit /b %errorlevel%

:run_with_python
call "%FALLBACK_PYTHON%" "%~dp0cmake_windows.py" "%CMAKE_EXE%" %*
exit /b %errorlevel%

:usage
echo Usage: qmclient_scripts\cmake-windows.cmd [cmake arguments]
echo Daily build: qmclient_scripts\cmake-windows.cmd --build cmake-build-fast --target game-client -j 8
echo First-time configure: qmclient_scripts\cmake-windows.cmd -G Ninja -S . -B cmake-build-fast -DCMAKE_BUILD_TYPE=Release
echo Cross-build Windows ARM64: set QM_MSVC_ARCH=arm64 then run this script
exit /b 1
