@echo off
title Mi A3 Renegade Windows PE diagnostics
echo [LAUREL WINDOWS PE USERSPACE] Command processor is running.
ver
echo.
reg query "HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\0" /v Identifier
echo.
echo [LAUREL WINDOWS PE] Ready for diagnostic commands.
