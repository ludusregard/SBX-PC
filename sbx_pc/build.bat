@echo off
rem Build sbx_pc (and the sbx launcher) for Windows, then for Linux in WSL:
rem   build.bat [preset]   (default win-amd64-relwithdebinfo)
rem
rem Windows: out\build\<preset>\sbx_pc.exe, logged to out\build.log.
rem Then the test install out\install\<preset> is laid out for the launcher
rem (run.bat opens it): sbx.exe at its root, the engine and its files in SBX\,
rem SBX\PATCH_DATA, ADDON_DATA and ASSETS\REMAP linked to ..\assets. Every
rem build deletes the last runs' sbx.toml, logs and frame dumps there and in
rem the build folder; the disc install (SBX\ASSETS, install.xml) is kept.
rem   set SBX_FRESH_INSTALL=1     also delete the disc install (set up again)
rem Linux: build.sh run in WSL with the matching linux-amd64-* preset,
rem out\build\<linux preset>\sbx_pc, logged to out\build_linux.log.
rem It runs only once the Windows build has succeeded, and needs WSL with
rem Ubuntu 24.04 and setup_linux.sh run once in it (docs\build_run.md).
rem   set SBX_NO_LINUX=1          skip the Linux build
rem   set SBX_WSL_DISTRO=<name>   the WSL distro to use (default: WSL's default)
rem
rem Configure runs every time. Logs are overwritten each run. On a failure
rem the last lines and every "error" line are shown and the window waits for
rem a key (set SBX_NOPAUSE=1 to skip that).
setlocal
cd /d "%~dp0"
set "PRESET=%~1"
if "%PRESET%"=="" set "PRESET=win-amd64-relwithdebinfo"
set "LPRESET=%PRESET:win-=linux-%"
set "B=out\build\%PRESET%"
if not exist out mkdir out
set "LOG=%CD%\out\build.log"
echo build.bat %PRESET% - %DATE% %TIME% > "%LOG%"

if not exist "generated\default\sources.cmake" (
  echo No generated code yet: run codegen.bat first.
  echo No generated code yet: run codegen.bat first. >> "%LOG%"
  goto :failed
)

echo === Windows: configuring ^(%PRESET%, %B%^)
cmake --preset %PRESET% -B "%B%" >> "%LOG%" 2>&1 || goto :failed

echo === Windows: building ^(the first build compiles the SDK and generated code: slow^)
cmake --build "%B%" >> "%LOG%" 2>&1 || goto :failed
if not exist "%B%\sbx_pc.exe" (
  echo The build reported success but %B%\sbx_pc.exe is missing. >> "%LOG%"
  goto :failed
)
call :stage || goto :failed
echo.
echo Built %B%\sbx_pc.exe; test install %I%  -  run.bat opens the launcher

rem ---- Linux, in WSL ----
if defined SBX_NO_LINUX (
  echo.
  echo Linux build skipped: SBX_NO_LINUX is set.
  goto :done
)
where wsl >nul 2>&1
if errorlevel 1 goto :no_wsl
set "WSL=wsl.exe"
if defined SBX_WSL_DISTRO set "WSL=wsl.exe -d %SBX_WSL_DISTRO%"
echo.
echo === Linux ^(WSL^): %LPRESET%
if defined SBX_FRESH_INSTALL (
  if defined WSLENV (set "WSLENV=%WSLENV%:SBX_FRESH_INSTALL") else (set "WSLENV=SBX_FRESH_INSTALL")
)
%WSL% --cd "%CD%" -e bash ./build.sh %LPRESET%
if errorlevel 1 goto :linux_failed
echo.
echo Both builds done: %I% and out\install\%LPRESET%

:done
if not defined SBX_NOPAUSE pause
exit /b 0

rem The test install: what the launcher expects (docs\launcher.md, "Layout").
:stage
set "I=out\install\%PRESET%"
set "G=%I%\SBX"
for %%A in ("%CD%\..\assets") do set "REPO_ASSETS=%%~fA"
echo === Windows: test install ^(%I%^)
echo === Test install %I% >> "%LOG%"
rem The last runs' leftovers: settings, logs, frame dumps (the caches stay).
for %%D in ("%B%" "%G%") do (
  if exist "%%~D\sbx.toml" del /f /q "%%~D\sbx.toml"
  if exist "%%~D\logs\" rmdir /s /q "%%~D\logs"
  if exist "%%~D\frame_dumps\" rmdir /s /q "%%~D\frame_dumps"
)
if defined SBX_FRESH_INSTALL (
  echo SBX_FRESH_INSTALL: deleting the disc install
  rem The link first: rmdir without /s removes only the link.
  if exist "%G%\ASSETS\REMAP" rmdir "%G%\ASSETS\REMAP"
  if exist "%G%\ASSETS\" rmdir /s /q "%G%\ASSETS"
  if exist "%G%\install.xml" del /f /q "%G%\install.xml"
)
if not exist "%G%\ASSETS\" mkdir "%G%\ASSETS"
rem The program files as this build made them: the old ones out first, so
rem nothing a build no longer makes stays behind. No .pdb copies: the exes
rem point debuggers at the build folder's.
for %%D in ("%I%" "%G%") do (
  for %%E in (exe dll pdb) do if exist "%%~D\*.%%E" del /f /q "%%~D\*.%%E"
)
rem The launcher at the root; the engine with every DLL and eos\ in SBX\.
copy /y "%B%\sbx.exe" "%I%\" >nul || exit /b 1
copy /y "%B%\SDL3rd.dll" "%I%\" >nul || exit /b 1
rem The launcher's text (data\LAUNCHER), as the build copied it.
if exist "%I%\LAUNCHER\" rmdir /s /q "%I%\LAUNCHER"
xcopy /e /i /y /q "%B%\LAUNCHER" "%I%\LAUNCHER" >nul || exit /b 1
copy /y "%B%\sbx_pc.exe" "%G%\" >nul || exit /b 1
rem The table schema (addresses only) beside the engine, as a release has it.
copy /y "%B%\TABLES.xml" "%G%\" >nul || exit /b 1
copy /y "%B%\*.dll" "%G%\" >nul || exit /b 1
if exist "%B%\eos\" xcopy /e /i /y /q "%B%\eos" "%G%\eos" >nul
rem Our content from the repo, linked so edits show without copying.
if not exist "%G%\PATCH_DATA" mklink /J "%G%\PATCH_DATA" "%REPO_ASSETS%\PATCH_DATA" >nul || exit /b 1
if not exist "%G%\ADDON_DATA" mklink /J "%G%\ADDON_DATA" "%REPO_ASSETS%\ADDON_DATA" >nul || exit /b 1
if not exist "%G%\ASSETS\REMAP" mklink /J "%G%\ASSETS\REMAP" "%REPO_ASSETS%\REMAP" >nul || exit /b 1
rem The manifest the launcher lists the folder by (install writes the same).
if not exist "%G%\game.xml" call :game_xml > "%G%\game.xml"
exit /b 0

:game_xml
echo ^<?xml version="1.0" encoding="utf-8"?^>
echo ^<!-- A game folder for the launcher: the engine it starts and the content it reads. --^>
echo ^<Game Id="sbx" Name="Shutokou Battle X" Engine="sbx_pc.exe" Content="ASSETS" Schema="1"^>
echo   ^<Disc Id="sbx"/^>
echo   ^<Disc Id="itc"/^>
echo ^</Game^>
exit /b 0

:no_wsl
echo.
echo ===== Linux build skipped: WSL isn't installed.
echo Install it with: wsl --install -d Ubuntu-24.04
echo then run ./setup_linux.sh once from sbx_pc inside it.
echo Set SBX_NO_LINUX=1 to build Windows only without this notice.
if not defined SBX_NOPAUSE pause
exit /b 0

:linux_failed
echo.
echo ===== Linux build FAILED ^(the Windows build is fine^).
echo Log: %CD%\out\build_linux.log
echo If WSL itself didn't start or couldn't open this folder: check
echo "wsl -l -v" for an Ubuntu 24.04 distro ^(SBX_WSL_DISTRO picks one^), and
echo run ./setup_linux.sh once from sbx_pc inside it.
if not defined SBX_NOPAUSE pause
exit /b 1

:failed
echo.
echo ===== FAILED. Last 40 lines of %LOG%:
powershell -NoProfile -Command "Get-Content -LiteralPath '%LOG%' -Tail 40"
echo.
echo ===== Lines mentioning errors:
findstr /i /n /c:"error" /c:"FAILED:" "%LOG%"
echo.
echo Full log: %LOG%
if not defined SBX_NOPAUSE pause
exit /b 1
