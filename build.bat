@echo off
setlocal
set VCVARS="C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat"

call %VCVARS% x64 >nul
if errorlevel 1 exit /b 1
cl /nologo /O2 /W4 enci.c /Fe:enci64.exe
if errorlevel 1 exit /b 1

call %VCVARS% x86 >nul
if errorlevel 1 exit /b 1
cl /nologo /O2 /W4 enci.c /Fe:enci32.exe
if errorlevel 1 exit /b 1

if exist enci.obj del /q enci.obj

echo Build OK: enci64.exe enci32.exe
