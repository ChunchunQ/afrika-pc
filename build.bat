@echo off
rem game\EBOOT.ELF -> C++ -> build\afrika\exe\MyGameRecomp.exe.
cd /d "%~dp0"
if not defined VSINSTALLDIR for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
set "PATH=%ProgramFiles%\LLVM\bin;%PATH%"
python tools\prepare.py
