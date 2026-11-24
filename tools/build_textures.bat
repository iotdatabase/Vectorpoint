@echo off
rem Rebuilds the game's compressed material textures (textures\*.dds) from the CC0 scans in textures\source.
rem Run from the project folder: tools\build_textures.bat [--preview <dir>] [--only <material>]
setlocal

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

if not exist build mkdir build
cl /nologo /std:c++20 /O2 /EHsc /W3 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Fo:build\ /Fe:build\texbuild.exe tools\texbuild.cpp /link /SUBSYSTEM:CONSOLE windowscodecs.lib ole32.lib
if errorlevel 1 exit /b 1

build\texbuild.exe textures\source textures %*
