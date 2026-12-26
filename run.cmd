@echo off
setlocal
pushd "%~dp0"
if not defined Qt6_ROOT if defined QT_ROOT_DIR set "Qt6_ROOT=%QT_ROOT_DIR%"
if defined Qt6_ROOT set "PATH=%Qt6_ROOT%\bin;%PATH%"
where cmake >nul 2>nul || (echo CMake 3.21+ required. See README.md. & popd & exit /b 1)
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release 1>&2
if errorlevel 1 goto fail
set "program=camera"
if /I "%~1"=="AI_Smart_camera" set "program=AI_Smart_camera"
if /I "%~1"=="Tofu7_48M_Management" set "program=Tofu7_48M_Management"
cmake --build build --config Release --target "%program%" --parallel 4 1>&2
if errorlevel 1 goto fail
if not "%program%"=="camera" goto alternate
"build\bin\camera.exe" %*
goto end
:alternate
"build\bin\%program%.exe" %2 %3 %4 %5 %6 %7 %8 %9
goto end
:fail
popd
exit /b 1
:end
set "rc=%errorlevel%"
popd
exit /b %rc%
