@echo off
setlocal
echo TikTok LIVE Dock - quick uninstall
echo.
echo Close OBS Studio before you continue.
echo.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0uninstall-plugin.ps1" -RemoveUserData %*
echo.
pause
