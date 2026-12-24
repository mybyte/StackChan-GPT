@echo off
setlocal
cd /d "%~dp0"
python -c "import sys; sys.exit(sys.version_info < (3, 10))" >nul 2>nul
if not errorlevel 1 (
    python wakeword\studio.py %*
    goto end
)
py -3 -c "import sys; sys.exit(sys.version_info < (3, 10))" >nul 2>nul
if not errorlevel 1 (
    py -3 wakeword\studio.py %*
    goto end
)
echo Wake Studio requires Python 3.10 or later. Install Python and run this launcher again.
pause
exit /b 1
:end
if errorlevel 1 pause
