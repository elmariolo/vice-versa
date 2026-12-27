@echo off
rem Builds Vice-Versa.dll with MSVC (x64).
setlocal
cd /d "%~dp0"

rem Already in a "x64 Native Tools" prompt: nothing to look for.
where cl >nul 2>nul
if not errorlevel 1 goto :have_cl

rem Visual Studio or its Build Tools (2022, or 2019), with the C++ workload.
set "VSDIR="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :look_in_folders
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if defined VSDIR if exist "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" goto :found

:look_in_folders
set "VSDIR="
for %%r in ("%ProgramFiles(x86)%" "%ProgramFiles%") do (
  for %%v in (2022 2019) do (
    for %%e in (BuildTools Community Professional Enterprise) do (
      if not defined VSDIR if exist "%%~r\Microsoft Visual Studio\%%v\%%e\VC\Auxiliary\Build\vcvars64.bat" set "VSDIR=%%~r\Microsoft Visual Studio\%%v\%%e"
    )
  )
)
if defined VSDIR goto :found
echo Visual Studio Build Tools with the C++ workload were not found.
echo Install "Desktop development with C++" in the Visual Studio Installer,
echo or run this file from the "x64 Native Tools Command Prompt for VS 2022".
exit /b 1

:found
echo Using %VSDIR%
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
where cl >nul 2>nul
if errorlevel 1 (
  echo vcvars64.bat did not set up the compiler. Check the C++ workload in the Visual Studio Installer.
  exit /b 1
)

:have_cl
if not exist build mkdir build
if not exist build\obj mkdir build\obj

set CFLAGS=/nologo /O2 /MT /W3 /EHsc /std:c++17 /utf-8 /DNDEBUG /DUNICODE /D_UNICODE /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Ithird_party\minhook\include /Ithird_party\imgui /Ithird_party\qrcodegen
set MHFLAGS=/nologo /O2 /MT /W3 /DNDEBUG /Ithird_party\minhook\include

cl %MHFLAGS% /c third_party\minhook\src\buffer.c third_party\minhook\src\hook.c third_party\minhook\src\trampoline.c third_party\minhook\src\hde\hde64.c /Fobuild\obj\ || goto :fail
cl %CFLAGS% /c src\dllmain.cpp src\phone_state.cpp src\game_image.cpp src\text_labels.cpp src\safe_mem.cpp src\log.cpp src\d3d12_hooks.cpp src\app_buttons.cpp src\real_phone_control.cpp src\overlay.cpp src\link_service.cpp src\link_menu.cpp src\input_block.cpp src\ringtone_sound.cpp src\game_icons.cpp third_party\qrcodegen\qrcodegen.cpp third_party\imgui\imgui.cpp third_party\imgui\imgui_draw.cpp third_party\imgui\imgui_tables.cpp third_party\imgui\imgui_widgets.cpp third_party\imgui\backends\imgui_impl_dx12.cpp /Fobuild\obj\ || goto :fail
rc /nologo /fo build\obj\font.res src\font.rc || goto :fail
link /nologo /DLL /OUT:build\Vice-Versa.dll build\obj\*.obj build\obj\font.res kernel32.lib user32.lib psapi.lib gdi32.lib d3dcompiler.lib winmm.lib shell32.lib ws2_32.lib ole32.lib oleaut32.lib mfplat.lib mfuuid.lib wmcodecdspuuid.lib windowscodecs.lib urlmon.lib iphlpapi.lib d3d12.lib dxgi.lib uuid.lib || goto :fail

if not exist build\watch mkdir build\watch
cl %CFLAGS% src\watch\vv_watch.cpp /Fobuild\watch\ /Fe:build\Vice-Versa-watch.exe /link /SUBSYSTEM:WINDOWS kernel32.lib shell32.lib || goto :fail

if not exist build\Vice-Versa.ini copy /y Vice-Versa.ini build\ >nul

echo.
echo Built build\Vice-Versa.dll and build\Vice-Versa-watch.exe (it goes in mods\Vice-Versa)
exit /b 0

:fail
echo.
echo Build failed.
exit /b 1
