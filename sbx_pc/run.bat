@echo off
rem Open the launcher in the test install build.bat lays out
rem (out\install\<preset>: sbx.exe, and the engine with its files in SBX\).
rem Set up the game from a disc image there; then Play starts the engine.
rem
rem   run.bat [options]         launcher options, e.g. run.bat --verify
rem   set SBX_PRESET=win-amd64-debug & run.bat     another build
rem
rem Settings live in SBX\sbx.toml (the F4 menu's Save button writes it); each
rem build deletes it, and this makes a new one with the launcher defaults.
setlocal
set "here=%~dp0"
set "here=%here:~0,-1%"
if "%SBX_PRESET%"=="" set "SBX_PRESET=win-amd64-relwithdebinfo"
set "root=%here%\out\install\%SBX_PRESET%"
if not exist "%root%\sbx.exe" (echo %root%\sbx.exe not found: run build.bat first & pause & exit /b 1)

set "settings=%root%\SBX\sbx.toml"
if not exist "%settings%" (
  echo # Shutoko Battle X settings, loaded at every start.
  echo # Written by the Save button in the F4 menu; safe to edit by hand while the
  echo # game is closed. One setting per line: name = value ^(strings in quotes^).
  echo # Launch options ^(--name=value^) and SBX_^<NAME^> variables win over this file.
  echo.
  echo # Made by run.bat from the launcher defaults
  echo fullscreen = true
  echo mnk_mode = false
) > "%settings%"

"%root%\sbx.exe" %*
