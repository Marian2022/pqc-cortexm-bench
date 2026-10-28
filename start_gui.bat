@echo off
rem start_gui.bat - launch the PQC Bench desktop app (host\pq_bench_gui.py).
rem
rem Double-click it, or run it from any directory: it resolves paths from its
rem own location. Uses the project virtualenv, which may live at the west
rem topdir (..\.venv, the documented layout) or inside this repo (.venv); falls
rem back to whatever "python" is on PATH. The console window stays open only
rem if the app exits with an error, so a startup failure stays readable.

setlocal
set "REPO=%~dp0"
set "PY=python"
if exist "%REPO%..\.venv\Scripts\python.exe" set "PY=%REPO%..\.venv\Scripts\python.exe"
if exist "%REPO%.venv\Scripts\python.exe" set "PY=%REPO%.venv\Scripts\python.exe"

cd /d "%REPO%"
"%PY%" host\pq_bench_gui.py %*
if errorlevel 1 pause
endlocal
