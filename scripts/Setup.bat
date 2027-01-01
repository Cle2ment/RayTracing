@echo off
setlocal
pushd "%~dp0.." || exit /b 1
echo [Setup] Working: "%CD%"

if exist "Peanut\Peanut\src\Peanut\Application.cpp" if exist "Peanut\xmake\compositor.lua" goto :build

echo [Setup] Initializing the Peanut submodule...
call git submodule update --init -- Peanut
if not "%errorlevel%"=="0" goto :failed

:build
echo [Setup] Building Peanut Studio and the RTX command line...
call xmake f -m release --rt_cuda=on -y
if not "%errorlevel%"=="0" goto :failed
call xmake build peanut-editor
if not "%errorlevel%"=="0" goto :failed
call xmake build peanut-cli
if not "%errorlevel%"=="0" goto :failed

echo [Setup] Build successful. Run "xmake run" to start Peanut Studio.
popd
exit /b 0

:failed
set "status=%errorlevel%"
echo [Setup] Failed with exit code %status%. 1>&2
popd
exit /b %status%
