@echo off
REM BUP Smart Hall — one-step setup & run (Windows)
cd /d %~dp0
echo ============================================
echo    BUP Smart Hall - Gate . Dining . Residents
echo ============================================
if not exist .venv (
  echo [1/3] Creating virtual environment...
  python -m venv .venv
)
echo [2/3] Installing requirements...
.venv\Scripts\pip install -q -r requirements.txt
echo [3/3] Starting server - open http://localhost:5000
.venv\Scripts\python run.py
pause
