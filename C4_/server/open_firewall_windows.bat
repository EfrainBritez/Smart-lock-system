@echo off
REM Run ONCE as administrator (right click -> Run as administrator).
REM Lets the Wio and the phones on the hotspot reach the Smart Lock server.
netsh advfirewall firewall add rule name="Smart Lock HTTPS" dir=in action=allow protocol=TCP localport=8443 profile=any
netsh advfirewall firewall add rule name="Smart Lock HTTP"  dir=in action=allow protocol=TCP localport=8080 profile=any
echo.
echo Done. To remove the rules later:
echo   netsh advfirewall firewall delete rule name="Smart Lock HTTPS"
echo   netsh advfirewall firewall delete rule name="Smart Lock HTTP"
pause
