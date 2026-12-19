@echo off
setlocal
set "EDA_ROOT=%~dp0"
if "%EDA_ROOT:~-1%"=="\" set "EDA_ROOT=%EDA_ROOT:~0,-1%"
set "EDA_PY=%EDA_ROOT%\.venv\Scripts\python.exe"
if not exist "%EDA_PY%" (
    echo [EDA STUDIO] ERROR: Virtual environment Python not found at "%EDA_PY%"
    pause
    exit /b 1
)
if defined PYTHONPATH (
    set "PYTHONPATH=%EDA_ROOT%\python;%PYTHONPATH%"
) else (
    set "PYTHONPATH=%EDA_ROOT%\python"
)
set "PYTHONIOENCODING=utf-8"
if exist "%EDA_ROOT%\.venv\Lib\site-packages\PySide6\plugins" (
    set "QT_PLUGIN_PATH=%EDA_ROOT%\.venv\Lib\site-packages\PySide6\plugins"
    set "QT_QPA_PLATFORM_PLUGIN_PATH=%EDA_ROOT%\.venv\Lib\site-packages\PySide6\plugins\platforms"
)
"%EDA_PY%" -m edastudio.cli gui %*
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
    echo [EDA STUDIO] GUI exited with code %RC%.
    pause
)
exit /b %RC%
