@echo off
setlocal enabledelayedexpansion

set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"

if not exist "%VCVARS%" (
    echo [ERROR] MSVC 2022 x64 BuildTools not found. Run inside a VS x64 Developer Command Prompt or install Build Tools.
    exit /b 1
)

call "%VCVARS%" >nul
if errorlevel 1 exit /b 1

set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "BUILD=%ROOT%\build"
if not exist "%BUILD%" mkdir "%BUILD%"

set CFLAGS=/nologo /O2 /EHsc /std:c++20 /W4 /WX- /MD /utf-8 /DNOMINMAX /I"%ROOT%\src" /I"%ROOT%\third_party" /Fo"%BUILD%\\"

echo [1/3] Building OpenXR-SimGoggles.dll (Pure OpenXR 1.1 Layer, zero D3D hooks) ...
cl.exe %CFLAGS% /LD ^
    "%ROOT%\src\goggles_layer.cpp" ^
    /Fe"%BUILD%\OpenXR-SimGoggles.dll" ^
    /link /DEF:"%ROOT%\src\goggles_exports.def" wintrust.lib crypt32.lib advapi32.lib
if errorlevel 1 exit /b 2

copy /Y "%ROOT%\manifest\XR_APILAYER_SIMGOGGLES_core.json" "%BUILD%\XR_APILAYER_SIMGOGGLES_core.json" >nul
copy /Y "%ROOT%\config\simgoggles.ini.example" "%BUILD%\simgoggles.ini.example" >nul

echo [2/3] Building SimGoggles-CLI.exe ...
cl.exe %CFLAGS% ^
    "%ROOT%\src\goggles_cli.cpp" ^
    /Fe"%BUILD%\SimGoggles-CLI.exe" ^
    /link wintrust.lib crypt32.lib advapi32.lib
if errorlevel 1 exit /b 3

echo [3/3] Building test_goggles.exe ...
cl.exe %CFLAGS% ^
    "%ROOT%\tests\test_goggles.cpp" ^
    /Fe"%BUILD%\test_goggles.exe" ^
    /link wintrust.lib crypt32.lib advapi32.lib
if errorlevel 1 exit /b 4

echo [SUCCESS] Built OpenXR-SimGoggles.dll, SimGoggles-CLI.exe, test_goggles.exe in "%BUILD%"
exit /b 0
