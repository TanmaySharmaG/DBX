@echo off
setlocal
cd /d "%~dp0"
where node >nul 2>nul
if errorlevel 1 (
  echo Node.js 22.12 or newer is required. Install Node.js, then run this file again.
  pause
  exit /b 1
)
if not exist node_modules (
  call npm.cmd ci --no-audit --no-fund
  if errorlevel 1 goto failed
)
if not exist build\dbx.exe (
  call npm.cmd run build:engine
  if errorlevel 1 goto failed
)
if not exist dist\index.html (
  call npm.cmd run build:web
  if errorlevel 1 goto failed
)
echo.
echo Open http://127.0.0.1:3001 in your browser.
echo Keep this window open while using DBX. Press Ctrl+C to stop.
echo.
call npm.cmd start
if errorlevel 1 goto failed
exit /b 0
:failed
echo.
echo DBX could not start. Read the error above and see README.md.
pause
exit /b 1
