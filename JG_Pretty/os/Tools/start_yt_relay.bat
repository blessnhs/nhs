@echo off
title JG OS YouTube Relay Server
echo Checking yt-dlp...
python -m yt_dlp --version >nul 2>&1
if errorlevel 1 (
    echo Installing yt-dlp...
    python -m pip install -U yt-dlp
)
python "%~dp0yt_relay_server.py" 8787
pause
