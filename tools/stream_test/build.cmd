@echo off
rem vcvars64.bat: o do C:\TIERES (VS 18 BuildTools) ou, no E:\Projetos, o do VS 2019 BuildTools.
set VCVARS=D:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat
if not exist "%VCVARS%" set VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat
call "%VCVARS%" >nul
cd /d "%~dp0"
rem n02_pack + lzma: o n02_stream.cpp comprime os states do Reconectar (LZMA) desde 2026-12.
cl /nologo /EHsc /D_CRT_SECURE_NO_WARNINGS /D_7ZIP_ST stream_test.cpp ..\..\common\n02_stream.cpp ..\..\common\nThread.cpp ..\..\common\n02_pack.cpp ..\..\common\lzma\LzFind.c ..\..\common\lzma\LzmaDec.c ..\..\common\lzma\LzmaEnc.c ws2_32.lib user32.lib
