@echo off
setlocal
pushd "%~dp0.." || exit /b 1
echo [Setup] Working: "%CD%"

if exist "Peanut\Peanut\src\Peanut\Application.cpp" if exist "Peanut\vendor\imgui\imgui.cpp" goto :build

echo [Setup] Initializing missing submodules...
call git submodule update --init --recursive
if not "%errorlevel%"=="0" goto :failed

:build
if exist "vendor\ispc\bin\ispc.exe" (echo [Setup] ISPC found) else (echo [Setup] ISPC not found)
echo [Setup] Starting xmake build...
call xmake f -m release -y
if not "%errorlevel%"=="0" goto :failed
call xmake build RayTracing
if not "%errorlevel%"=="0" goto :failed

echo [Setup] Build successful.
popd
exit /b 0

:failed
set "status=%errorlevel%"
echo [Setup] Failed with exit code %status%. 1>&2
popd
exit /b %status%
