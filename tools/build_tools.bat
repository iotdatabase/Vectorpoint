@echo off
rem Builds Vectorpoint's C++ asset tools into build\tools\. Run from the project folder: tools\build_tools.bat [tool ...]
rem With no names it builds them all. The tools themselves are run from the project folder too, e.g.
rem   build\tools\motionbuild.exe --report
setlocal enabledelayedexpansion

where cl >nul 2>nul
if errorlevel 1 (
    if exist "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" (
        call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
    ) else if exist "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" (
        call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
    ) else if exist "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat" (
        call "C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
    ) else (
        echo Could not find Visual Studio vcvars64.bat
        exit /b 1
    )
)

if not exist build\tools\obj mkdir build\tools\obj
set BASE=/nologo /std:c++20 /O2 /EHsc /utf-8 /MP /DUNICODE /D_UNICODE /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /Itools /Ithird_party
set FLAGS=%BASE% /W3
set LIBS=windowscodecs.lib ole32.lib user32.lib

rem The shared library: our toolkit plus the third-party code (built once, rebuilt when a source is newer).
set LIBSRC=tools\common\toolkit.cpp
for %%f in (tools\common\*.cpp) do if /i not "%%f"=="tools\common\toolkit.cpp" set LIBSRC=!LIBSRC! %%f
set TP=third_party\meshoptimizer\allocator.cpp third_party\meshoptimizer\simplifier.cpp third_party\meshoptimizer\indexgenerator.cpp third_party\meshoptimizer\vcacheoptimizer.cpp third_party\xatlas\xatlas.cpp
if not exist build\tools\obj\thirdparty.lib (
    echo Compiling third-party libraries...
    cl %BASE% /W0 /c /Fo:build\tools\obj\ %TP% || exit /b 1
    cl /nologo /O2 /W0 /c /TC /Fo:build\tools\obj\ufbx.obj third_party\ufbx\ufbx.c || exit /b 1
    lib /nologo /OUT:build\tools\obj\thirdparty.lib build\tools\obj\allocator.obj build\tools\obj\simplifier.obj build\tools\obj\indexgenerator.obj build\tools\obj\vcacheoptimizer.obj build\tools\obj\xatlas.obj build\tools\obj\ufbx.obj || exit /b 1
)
echo Compiling the toolkit...
if not exist build\tools\obj\kit mkdir build\tools\obj\kit
cl %FLAGS% /c /Fo:build\tools\obj\kit\ %LIBSRC% || exit /b 1
lib /nologo /OUT:build\tools\obj\toolkit.lib build\tools\obj\kit\*.obj || exit /b 1

set TOOLS=%*
if "%TOOLS%"=="" set TOOLS=motionbuild humanbuild wpnbuild mapbuild dogbuild stationbuild charbuild propbuild sndbuild nadebuild
for %%t in (%TOOLS%) do (
    echo Compiling %%t.exe...
    cl %FLAGS% /Fo:build\tools\obj\ /Fe:build\tools\%%t.exe tools\%%t.cpp build\tools\obj\toolkit.lib build\tools\obj\thirdparty.lib /link /SUBSYSTEM:CONSOLE %LIBS% || exit /b 1
)
echo Tools built.
exit /b 0
