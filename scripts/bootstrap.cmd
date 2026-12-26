@echo off
rem Called by Start.cmd. Changes to PATH and Qt6_ROOT apply only to this launcher.
if not defined Qt6_ROOT if defined QT_ROOT_DIR set "Qt6_ROOT=%QT_ROOT_DIR%"
if not defined Qt6_ROOT if exist "local\Qt\6.8.3\msvc2022_64\bin\Qt6Core.dll" set "Qt6_ROOT=%CD%\local\Qt\6.8.3\msvc2022_64"
if not defined Qt6_ROOT if not defined CMAKE_PREFIX_PATH for /d %%q in ("C:\Qt\6.*") do if exist "%%~fq\msvc2022_64\bin\Qt6Core.dll" set "Qt6_ROOT=%%~fq\msvc2022_64"
if defined TOFU_NO_INSTALL exit /b 0
if defined CI exit /b 0
if exist "%ProgramFiles%\CMake\bin\cmake.exe" set "PATH=%ProgramFiles%\CMake\bin;%PATH%"
where cmake >nul 2>nul || (
    call :install Kitware.CMake
    if errorlevel 1 exit /b 1
    set "PATH=%ProgramFiles%\CMake\bin;%PATH%"
)
if not defined VCToolsInstallDir (
    set "hasVC="
    if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" (
        for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "hasVC=1"
    )
    if not defined hasVC (
        call :install Microsoft.VisualStudio.2022.BuildTools --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
        if errorlevel 1 exit /b 1
    )
)
if not defined Qt6_ROOT if not defined CMAKE_PREFIX_PATH (
    echo Install Qt 6.8.3 MSVC x64 under local\Qt via aqtinstall using isolated Python?
    choice /C YN /N /M "[Y/N] "
    if errorlevel 2 exit /b 1
    where py >nul 2>nul || (
        call :install Python.Python.3.12
        echo Please reopen Start.cmd after installing Python.
        exit /b 1
    )
    if not exist "local\qt-setup\Scripts\python.exe" py -3 -m venv local\qt-setup
    if not exist "local\qt-setup\Scripts\python.exe" exit /b 1
    local\qt-setup\Scripts\python.exe -m pip install "aqtinstall>=3.1,<4" || exit /b 1
    local\qt-setup\Scripts\python.exe -m aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -O local\Qt --archives qtbase || exit /b 1
    set "Qt6_ROOT=%CD%\local\Qt\6.8.3\msvc2022_64"
)
where ffmpeg >nul 2>nul || (
    echo Video playback is optional. Reopen Start.cmd after installation to refresh PATH.
    call :install Gyan.FFmpeg
)
exit /b 0
:install
where winget >nul 2>nul || (echo Install %1 manually. & exit /b 1)
choice /C YN /N /M "Install %1 with winget? [Y/N] "
if errorlevel 2 exit /b 1
winget install --exact --id %*
exit /b %errorlevel%
