@echo off
rem Clears leftovers from the main repo (the folder above sbx_pc):
rem   - __pycache__ folders (Python's bytecode caches from the tools)
rem   - *.orig and *.rej files (left by patches that didn't apply cleanly)
rem   - a stale .git\index.lock (only when no git.exe is running)
rem   - in each build folder (sbx_pc\out\build\*) and test install
rem     (sbx_pc\out\install\*\SBX): the runs' sbx.toml, logs and frame
rem     dumps, and the old run.bat copies the build folders still have
rem The rest of rexglue-sdk, assets and the build output is left alone, the
rem disc installs too. It lists what it finds and asks first.
setlocal EnableDelayedExpansion
for %%i in ("%~dp0..") do set "ROOT=%%~fi"
set COUNT=0

for /d /r "%ROOT%" %%d in (__pycache__) do (
  if exist "%%d\" call :add "%%d"
)
for /r "%ROOT%" %%f in (*.orig *.rej) do call :add "%%f"
for /d %%b in ("%ROOT%\sbx_pc\out\build\*" "%ROOT%\sbx_pc\out\install\*") do (
  set "D=%%~fb"
  if exist "%%~fb\SBX\" set "D=%%~fb\SBX"
  for %%n in (sbx.toml logs frame_dumps) do (
    if exist "!D!\%%n" call :add_any "!D!\%%n"
  )
  if exist "%%~fb\run.bat" call :add_any "%%~fb\run.bat"
)
set "LOCK=%ROOT%\.git\index.lock"
if exist "%LOCK%" (
  tasklist /fi "imagename eq git.exe" 2>nul | find /i "git.exe" >nul
  if errorlevel 1 (
    call :add "%LOCK%"
  ) else (
    echo .git\index.lock left alone: git is running.
  )
)

if !COUNT! EQU 0 (
  echo Nothing to clean.
  goto :end
)
echo.
echo These will be deleted:
for /L %%i in (1,1,!COUNT!) do echo   !ITEM_%%i!
echo.
set /p "ANSWER=Delete them? (y/n) "
if /I not "!ANSWER!"=="y" (
  echo Nothing deleted.
  goto :end
)
for /L %%i in (1,1,!COUNT!) do (
  set "P=!ITEM_%%i!"
  if exist "!P!\*" (
    rmdir /s /q "!P!" && echo Deleted folder !P!
  ) else (
    del /f /q "!P!" && echo Deleted file   !P!
  )
)
goto :end

rem Adds an item unless it's in rexglue-sdk, assets or the build output.
:add
set "P=%~1"
echo "!P!" | findstr /i /c:"\rexglue-sdk\" /c:"\assets\" /c:"\sbx_pc\out\" /c:"\sbx_pc\release\" /c:"\sbx_pc\release_test\" /c:"\sbx_pc\thirdparty\" >nul
if not errorlevel 1 exit /b
set /a COUNT+=1
set "ITEM_!COUNT!=!P!"
exit /b

rem Adds an item without the checks above (the build output's leftovers).
:add_any
set /a COUNT+=1
set "ITEM_!COUNT!=%~1"
exit /b

:end
echo.
pause
