@echo off
cd /d "%~dp0"
where cl >nul 2>&1 && goto msvc
where g++ >nul 2>&1 && goto mingw
echo No C++ compiler found. Either:
echo   - run this from "x64 Native Tools Command Prompt for VS" (Visual Studio Build Tools), or
echo   - install MinGW-w64:  winget install BrechtSanders.WinLibs.POSIX.UCRT   (then open a new terminal)
pause & exit /b 1
:msvc
rc /nologo app.rc || goto fail
cl /nologo /O2 /EHsc /std:c++17 main.cpp app.res /Fe:Earwig.exe /link /SUBSYSTEM:WINDOWS || goto fail
goto done
:mingw
windres app.rc -O coff -o app_res.o || goto fail
g++ -O2 -std=c++17 -mwindows -static main.cpp app_res.o -o Earwig.exe -lws2_32 -lbthprops -lcomctl32 -lgdi32 -ladvapi32 || goto fail
:done
echo.
echo Built Earwig.exe
pause & exit /b 0
:fail
echo Build failed.
pause & exit /b 1
