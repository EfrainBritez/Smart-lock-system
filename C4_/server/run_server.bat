@echo off
REM Start the Smart Lock server. Run make_cert.py once before the first start.
cd /d "%~dp0"
python server.py
pause
