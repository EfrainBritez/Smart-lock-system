@echo off
REM Start the Smart Lock server (plain HTTP on port 8080). token.txt must exist (python make_cert.py creates it once).
cd /d "%~dp0"
python server.py
pause
