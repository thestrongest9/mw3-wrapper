@echo off
rem Builds ddraw.dll (32-bit, like the game) into wrapper\build. Needs Visual Studio with C++ tools.
setlocal
cd /d "%~dp0"
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
for /f "usebackq delims=" %%i in (`vswhere -version "[17,18)" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS for /f "usebackq delims=" %%i in (`vswhere -latest -products * -property installationPath`) do set "VS=%%i"
if not defined VS (echo Visual Studio C++ tools not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsamd64_x86.bat" >nul || exit /b 1
if not exist build mkdir build
rc /nologo /fobuild\launcher.res src\launcher.rc || exit /b 1
cl /nologo /std:c++17 /O2 /MT /EHsc /W3 /wd4838 /D_CRT_SECURE_NO_WARNINGS /LD src\ddraw.cpp src\gl.cpp src\hooks.cpp src\game.cpp src\music.cpp src\import.cpp src\launcher.cpp build\launcher.res ^
   /Fobuild\ /Febuild\ddraw.dll /link /DEF:src\ddraw.def /IMPLIB:build\ddraw_wrap.lib ^
   user32.lib gdi32.lib opengl32.lib winmm.lib dxguid.lib dinput8.lib ole32.lib mfuuid.lib comctl32.lib shell32.lib advapi32.lib version.lib ^
   /MANIFEST:EMBED,ID=2 "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'"
exit /b %errorlevel%
