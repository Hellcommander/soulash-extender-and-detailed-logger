@echo off
rem After a Soulash 2 update, BEFORE starting the game: checks that the
rem extender proxy is still installed and that every plugin still finds and
rem verifies its game code in the new executable. Changes nothing.
rem
rem   CheckGameUpdate.cmd                       uses SOULASH2_GAME_DIR or the default Steam folder
rem   CheckGameUpdate.cmd "D:\path\to\Soulash 2"
rem
rem Needs a build (scripts\build.ps1 or scripts\test.ps1): it runs
rem .build\native-tests.exe --layouts, which maps the game exe without running it.
setlocal
set "GAME=%~1"
if "%GAME%"=="" set "GAME=%SOULASH2_GAME_DIR%"
if "%GAME%"=="" set "GAME=D:\games\Steam\steamapps\common\Soulash 2"
set "TESTS=%~dp0..\.build\native-tests.exe"
rem PowerShell 7 when installed; otherwise Windows PowerShell without a module
rem path inherited from a PowerShell 7 parent (it cannot load its own modules then).
set "PS=powershell.exe"
where pwsh.exe >nul 2>nul && set "PS=pwsh.exe"
if "%PS%"=="powershell.exe" set "PSModulePath="

if not exist "%GAME%\Soulash 2.exe" (
    echo Soulash 2.exe not found in "%GAME%". Pass the game folder as the first argument.
    goto :done
)
if not exist "%TESTS%" (
    echo %TESTS% not found. Build first: pwsh -NoProfile -File scripts\test.ps1
    goto :done
)

echo == Game build
set /p VERSION=<"%GAME%\version.txt"
echo version.txt: %VERSION%
%PS% -NoProfile -Command "'Soulash 2.exe SHA-256: ' + (Get-FileHash -Algorithm SHA256 -LiteralPath '%GAME%\Soulash 2.exe').Hash.ToLowerInvariant()"
echo.

echo == Proxy install (report only)
%PS% -NoProfile -ExecutionPolicy Bypass -File "%~dp0repair-install.ps1" -GameDir "%GAME%"
echo.

echo == Plugin game code on this build
"%TESTS%" --layouts "%GAME%\Soulash 2.exe"
if errorlevel 1 (
    echo.
    echo Some plugins will go inactive on this build. The game itself still runs normally.
) else (
    echo.
    echo All plugins should load normally. After the first start, SoulashExtender\compat-report.txt confirms it.
)

:done
echo.
pause
endlocal
