@echo off
title Mi A3 Renegade Windows PE USB diagnostics
echo [LAUREL WINDOWS PE USERSPACE] USB diagnostic image.
ver
echo.
echo Starting native ARM64 USB inventory and Wpeinit.
%SYSTEMROOT%\System32\laurel-usb-diag.exe
echo.
echo [LAUREL WINDOWS PE] Ready. Diagnostic log: X:\laurel-usb-diag.log
