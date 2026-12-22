@echo off
chcp 65001 >nul
title Smart Fish Tank Control Console

set "SCRIPT_PATH=%~dp0console\server.py"

where python >nul 2>nul
if %errorlevel%==0 (
    python "%SCRIPT_PATH%"
    goto :eof
)

where py >nul 2>nul
if %errorlevel%==0 (
    py -3 "%SCRIPT_PATH%"
    goto :eof
)

echo [Error] Python 3 not found in PATH. Please install Python 3 or open tools\console\server.py manually.
pause
