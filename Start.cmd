@echo off
setlocal EnableExtensions DisableDelayedExpansion
pushd "%~dp0" || exit /b 1
call scripts\bootstrap.cmd
if errorlevel 1 goto fail
popd
"%~dp0run.cmd" %*
:fail
echo Setup stopped. See docs\start.md for manual installation.
if not defined CI if not defined TOFU_NO_INSTALL pause
popd
exit /b 1
