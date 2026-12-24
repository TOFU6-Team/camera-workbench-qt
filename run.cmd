@echo off
setlocal
pushd "%~dp0"
if defined Qt6_ROOT set "PATH=%Qt6_ROOT%\bin;%PATH%"
where cmake >nul 2>nul || (echo CMake 3.21+ required. See README.md. & popd & exit /b 1)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release 1>&2
if errorlevel 1 goto fail
cmake --build build --config Release --parallel 4 1>&2
if errorlevel 1 goto fail
if /I "%~1"=="AI_Smart_camera" goto smart
if /I "%~1"=="Tofu7_48M_Management" goto tofu
"build\bin\camera.exe" %*
goto end
:smart
"build\bin\AI_Smart_camera.exe"
goto end
:tofu
"build\bin\Tofu7_48M_Management.exe"
goto end
:fail
popd
exit /b 1
:end
set "rc=%errorlevel%"
popd
exit /b %rc%
