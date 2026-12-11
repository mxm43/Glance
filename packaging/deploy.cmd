@echo off
rem Wrapper that runs deploy.ps1 with a per-process execution-policy bypass,
rem so it works even when the machine policy is "Restricted".
rem All arguments are forwarded, e.g.:
rem   deploy.cmd -BuildDir ..\build-release -OutDir D:\Apps\Glance
setlocal
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0deploy.ps1" %*
if errorlevel 1 (
    echo.
    echo Packaging failed.
    exit /b 1
)
