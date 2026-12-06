@echo off
setlocal
cd /d "%~dp0"

rem reb.bat passes MT down; unset, this is this machine's SDK.
if not defined MT set MT="C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\mt.exe"

echo Compiling resources...
windres builder.rc -O coff -o builder.res
if errorlevel 1 goto :fail

echo Compiling Setup.ini Builder...
g++ -O2 -mwindows -municode -static-libgcc -static-libstdc++ builder.cpp builder.res -o SetupIniBuilder.exe -lcomctl32 -lcomdlg32 -lole32 -loleaut32 -luuid -lshell32
if errorlevel 1 goto :fail

echo Embedding manifest...
%MT% -manifest builder.manifest -outputresource:"SetupIniBuilder.exe;#1"
if errorlevel 1 goto :fail

echo Builder built: SetupIniBuilder.exe
goto :end

:fail
echo Builder build failed.
exit /b 1

:end
endlocal
