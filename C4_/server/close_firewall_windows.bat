@echo off
REM Run as administrator (right click -> Run as administrator).
REM Removes the firewall rules created by open_firewall_windows.bat.
netsh advfirewall firewall delete rule name="Smart Lock HTTPS"
netsh advfirewall firewall delete rule name="Smart Lock HTTP"
echo.
echo Done. The Wio and other devices can no longer reach the server.
echo (If a rule was not there, the messages above say "No rules match": that is fine.)
pause
