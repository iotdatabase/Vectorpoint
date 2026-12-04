@echo off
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

if not exist build mkdir build

set COMMON_FLAGS=/nologo /std:c++20 /O2 /EHsc /W3 /utf-8 /MP /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Isrc /Fo:build\
set GAME_LIBS=user32.lib gdi32.lib d3d11.lib dxgi.lib d3dcompiler.lib d2d1.lib dwrite.lib winmm.lib windowscodecs.lib ole32.lib xaudio2.lib ws2_32.lib bcrypt.lib

echo Compiling Vectorpoint icon resource...
rc /nologo /fo build\vectorpoint.res src\resource.rc
if errorlevel 1 exit /b 1

echo Compiling Vectorpoint.exe...
cl %COMMON_FLAGS% /Fe:build\Vectorpoint.exe src\weapons.cpp src\profile.cpp src\gamepad.cpp src\map.cpp src\level.cpp src\lightbake.cpp src\detail.cpp src\props.cpp src\sim.cpp src\audio_mix.cpp src\acoustics.cpp src\audio.cpp src\ragdoll.cpp src\particles.cpp src\motion.cpp src\hitreact.cpp src\human.cpp src\gear.cpp src\creator.cpp src\creator_render.cpp src\operators.cpp src\operators_render.cpp src\menu_render.cpp src\loadout_render.cpp src\gltf_model.cpp src\renderer.cpp src\scene.cpp src\hud.cpp src\editor.cpp src\editor_render.cpp src\net.cpp src\netgame.cpp src\main.cpp build\vectorpoint.res /link /SUBSYSTEM:WINDOWS %GAME_LIBS%
if errorlevel 1 exit /b 1

echo Compiling VectorpointTests.exe...
cl %COMMON_FLAGS% /Fe:build\VectorpointTests.exe src\weapons.cpp src\profile.cpp src\gamepad.cpp src\map.cpp src\level.cpp src\lightbake.cpp src\detail.cpp src\props.cpp src\editor.cpp src\sim.cpp src\audio_mix.cpp src\acoustics.cpp src\ragdoll.cpp src\motion.cpp src\hitreact.cpp src\human.cpp src\gear.cpp src\creator.cpp src\operators.cpp src\net.cpp src\netgame.cpp tests\sim_tests.cpp /link /SUBSYSTEM:CONSOLE user32.lib ws2_32.lib bcrypt.lib
if errorlevel 1 exit /b 1

echo Build succeeded!
exit /b 0
