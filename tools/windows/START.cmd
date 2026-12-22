@echo off
setlocal EnableExtensions DisableDelayedExpansion
pushd "%~dp0" || goto badpath
if not exist "runtime\python.exe" goto incomplete
if not exist "runtime\python314.zip" goto incomplete
if not exist "launcher.py" goto incomplete
if not exist "flash.py" goto incomplete
if not exist "image.sha256" goto incomplete
set "CHECK_ONLY="
if /I "%~1"=="--check" set "CHECK_ONLY=--check"
".\runtime\python.exe" -I -B -X utf8 -u -c "import os, runpy, sys; sys.path.append(os.getcwd()); runpy.run_path('launcher.py', run_name='__main__')" %CHECK_ONLY%
set "CL_STATUS=%ERRORLEVEL%"
popd
if not "%CL_STATUS%"=="0" echo If startup failed, use Windows 10/11 x64 and extract ALL files first.
if not defined CHECK_ONLY pause
exit /b %CL_STATUS%
:incomplete
popd
:badpath
echo Please extract the entire ZIP to a local folder before running START.cmd.
if /I not "%~1"=="--check" pause
exit /b 1
