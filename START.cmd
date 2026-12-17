@echo off
setlocal
pushd "%~dp0" || exit /b 1
echo.
echo    OpenSLI  /  Orbit  /  Windows x64
echo    Tests Vulkan rendering in this folder. No installation required.
echo.
if not exist "OpenSLI.exe" goto missing
if not exist "orbit.spv" goto missing
"OpenSLI.exe"
set "code=%ERRORLEVEL%"
if "%code%"=="0" goto report
if "%code%"=="2" goto report
echo.
echo Unable to complete the test. Check your Vulkan graphics drivers.
echo See README.md for troubleshooting.
goto done
:report
if exist "results\latest.html" start "" "results\latest.html"
echo.
echo The detailed results are in the newest run folder under results.
goto done
:missing
echo Extract the whole ZIP to a writable folder before launching.
set "code=1"
:done
pause
popd
exit /b %code%
