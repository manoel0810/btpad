@echo off
setlocal

REM btpad - build do plugin Dashlaunch (XEXDLL) com o XDK do Xbox 360.
REM Requer XEDK apontando para a raiz do XDK. Rodar de dentro de xbox360\.
REM Saida: xbox360\btpad.xex

if "%XEDK%"=="" (
  echo Defina XEDK com a pasta do XDK do Xbox 360.
  exit /b 1
)

set OUTNAME=btpad
set BUILD_DIR=build
set INCLUDE=%XEDK%\include\xbox
set LIB=%XEDK%\lib\xbox
set BIN=%XEDK%\bin\win32

if not exist %BUILD_DIR% mkdir %BUILD_DIR%

REM Tudo compilado como C++ (/TP), como no UsbdSecPatch: o compilador do XDK nao aceita C99.
"%BIN%\cl.exe" /c /Zi /nologo /W3 /WX- /Ox /Os /D NDEBUG /D _XBOX /GF /Gm- /MT /GS- /Gy /fp:fast /fp:except- /Zc:wchar_t /Zc:forScope /GR- /openmp- /Fo"%BUILD_DIR%/" /Fd"%BUILD_DIR%/" /FI"%XEDK%/include/xbox/xbox_intellisense_platform.h" /TP ^
  ..\core\hci.c ..\core\l2cap.c ..\core\sdp.c ..\core\hid.c ..\core\ds4.c usb_transport.c xinput_hook.c vpad.c plugin.c
if errorlevel 1 exit /b 1

echo Linkando a DLL...
"%BIN%\link.exe" /NOLOGO /OUT:"%BUILD_DIR%/%OUTNAME%.exe" /INCREMENTAL:NO xapilib.lib xboxkrnl.lib /DEBUG /PDB:"%BUILD_DIR%/%OUTNAME%.pdb" /STACK:"262144","262144" /OPT:REF /OPT:ICF /RELEASE /IMPLIB:"%BUILD_DIR%/%OUTNAME%.lib" ^
  %BUILD_DIR%/hci.obj %BUILD_DIR%/l2cap.obj %BUILD_DIR%/sdp.obj %BUILD_DIR%/hid.obj %BUILD_DIR%/ds4.obj %BUILD_DIR%/usb_transport.obj %BUILD_DIR%/xinput_hook.obj %BUILD_DIR%/vpad.obj %BUILD_DIR%/plugin.obj ^
  /ignore:4089 /dll /entry:"_DllMainCRTStartup" /ALIGN:128,4096 /XEX:NO
if errorlevel 1 exit /b 1

echo Gerando o XEXDLL...
"%BIN%\imagexex.exe" /nologo /config:"xex.xml" /out:"%OUTNAME%.xex" "%BUILD_DIR%/%OUTNAME%.exe"
if errorlevel 1 exit /b 1

echo Pronto: %OUTNAME%.xex
