@echo off
rem DLL de teste (WECAMP_BROADCASTER + N02_STREAM_LOCAL_TEST, em out\dll) e o fake_emu.exe.
setlocal
cd /d "%~dp0"
if not exist out mkdir out
rem Sem "for /f" (o cmd /c dele quebra as aspas do "(x86)"); -all porque aqui o VS 2019 BuildTools consta como instalacao incompleta.
set VSWHERE="%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
%VSWHERE% -all -latest -prerelease -products * -property installationPath > out\vsdir.txt
%VSWHERE% -all -latest -prerelease -products * -property installationVersion > out\vsver.txt
set /p VSDIR=<out\vsdir.txt
set /p VSVER=<out\vsver.txt
if not defined VSDIR (echo Visual Studio nao encontrado& exit /b 1)
set TOOLSET=v142
if "%VSVER:~0,3%"=="17." set TOOLSET=v143
if "%VSVER:~0,3%"=="18." set TOOLSET=v145
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
msbuild ..\..\n02p.vcxproj /nologo /v:m /p:Configuration=Release /p:Platform=x64 /p:WindowsTargetPlatformVersion=10.0 /p:PlatformToolset=%TOOLSET% /p:ExtraDefines="WECAMP_BROADCASTER;N02_STREAM_LOCAL_TEST" /p:OutDir=%~dp0out\dll\ /p:IntDir=%~dp0out\obj\
if errorlevel 1 exit /b 1
cl /nologo /O2 /EHsc /D_CRT_SECURE_NO_WARNINGS /Fo:out\ /Fe:out\fake_emu.exe fake_emu.cpp winmm.lib
