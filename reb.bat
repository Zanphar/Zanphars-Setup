@echo off
setlocal
cd /d "%~dp0"

rem CI sets MT and OUTDIR; unset, these defaults are this machine's.
if not defined MT set MT="C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\mt.exe"
if not defined OUTDIR set OUTDIR=C:\Users\Bored\Desktop\Projects

echo [1/11] Packing payload.bin...
python pack.py
if errorlevel 1 goto :fail

echo [2/11] Checking payload content and unpacking...
python check_payload.py --no-pack
if errorlevel 1 goto :fail

echo [3/11] Checking document selection...
python check_docs.py --no-pack
if errorlevel 1 goto :fail

echo [4/11] Checking uninstaller file removal...
python check_uninstaller.py
if errorlevel 1 goto :fail

echo [5/11] Compiling Setup.ini Builder...
call "%~dp0builder.bat"
if errorlevel 1 goto :fail

echo [6/11] Compiling uninstaller stub...
windres uninstaller.rc -O coff -o uninstaller_stub.res
if errorlevel 1 goto :fail
rem -static, not just -static-libgcc/-static-libstdc++: the runtime pulls in
rem libwinpthread-1.dll, which Windows does not ship, so the exe would not start
rem on a machine without MinGW.
g++ -O2 -s -mwindows -municode -static uninstaller.cpp uninstaller_stub.res -o uninstaller_stub.exe -lcomctl32 -lshell32 -lole32 -luuid -ladvapi32
if errorlevel 1 goto :fail
%MT% -manifest app.manifest -outputresource:"uninstaller_stub.exe;#1"
if errorlevel 1 goto :fail

echo [7/11] Compiling resources...
windres installer.rc -O coff -o installer.res
if errorlevel 1 goto :fail

echo [8/11] Compiling installer...
rem -static for the same reason as the uninstaller stub above.
g++ -O2 -mwindows -municode -static installer.cpp installer.res -o "Zanphar's Setup.exe" -lcomctl32 -lshell32 -lole32 -loleaut32 -luuid -ladvapi32 -lcomdlg32 -lshlwapi
if errorlevel 1 goto :fail

echo [9/11] Embedding UAC manifest...
%MT% -manifest app.manifest -outputresource:"Zanphar's Setup.exe;#1"
if errorlevel 1 goto :fail

echo [10/11] Checking embedded branding...
python check_branding.py "Zanphar's Setup.exe"
if errorlevel 1 goto :fail

echo [11/11] Moving output...
if not exist "%OUTDIR%" mkdir "%OUTDIR%"
move /Y "Zanphar's Setup.exe" "%OUTDIR%\Zanphar's Setup.exe"
if errorlevel 1 goto :fail

echo Build completed successfully.
goto :end

:fail
echo Build failed - nothing was published.
exit /b 1

:end
endlocal
