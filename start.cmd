@echo off
setlocal
set "EDA_ROOT=%~dp0"
if "%EDA_ROOT:~-1%"=="\" set "EDA_ROOT=%EDA_ROOT:~0,-1%"
set "EDA_PY=%EDA_ROOT%\runtime\python.exe"
set "EDA_SP=%EDA_ROOT%\runtime\Lib\site-packages"
if not exist "%EDA_PY%" (
    set "EDA_PY=%EDA_ROOT%\.venv\Scripts\python.exe"
    set "EDA_SP=%EDA_ROOT%\.venv\Lib\site-packages"
)
if not exist "%EDA_PY%" (
    echo [EDA STUDIO] Python runtime not found. Unzip the whole package first, then run this file again.
    pause
    exit /b 1
)
set "PYTHONHOME="
set "PYTHONNOUSERSITE=1"
set "PYTHONPATH=%EDA_ROOT%\python"
set "PYTHONIOENCODING=utf-8"
if exist "%EDA_SP%\PySide6\plugins" (
    set "QT_PLUGIN_PATH=%EDA_SP%\PySide6\plugins"
    set "QT_QPA_PLATFORM_PLUGIN_PATH=%EDA_SP%\PySide6\plugins\platforms"
)
if not defined EDA_STUDIO_OSS_CAD_DIR if exist "%EDA_ROOT%\tools\yosys\bin\yosys.exe" set "EDA_STUDIO_OSS_CAD_DIR=%EDA_ROOT%\tools\yosys"
echo Starting EDA STUDIO, please wait about 10 seconds...
"%EDA_PY%" -m edastudio.cli gui %*
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
    echo [EDA STUDIO] GUI exited with code %RC%.
    pause
)
exit /b %RC%
