@echo off
setlocal
cd /d "%~dp0"
where cl.exe >nul 2>nul
if errorlevel 1 (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat"
)
where cl.exe >nul 2>nul || (echo Run this from an x64 Native Tools Command Prompt. & exit /b 1)
if not exist build mkdir build
cd build
set "flags=/nologo /std:c++17 /EHsc /utf-8 /O1 /MT /Brepro"
cl %flags% ..\src\OrbitLimit.cpp /link /subsystem:windows user32.lib gdi32.lib gdiplus.lib dwmapi.lib advapi32.lib shell32.lib windowsapp.lib winhttp.lib || exit /b 1
cl %flags% ..\src\OrbitCtl.cpp /link user32.lib windowsapp.lib || exit /b 1
