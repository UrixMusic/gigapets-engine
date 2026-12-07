@echo off
rem Build typed.dll. Needs the same g++ as the game was built with, the game's source folder (SRC), SDL2, and the import library the game's NATIVE=1 build writes:
rem   make -j12 RELEASE=1 NATIVE=1      -> build/GigaPets.exe and build/libgigapets-release-native.a
rem (the dll finds the game's functions through that library; it names GigaPets.exe, so use it with that exe)
if "%SRC%"=="" set SRC=..\..\..\..\src
if "%SDL%"=="" set SDL=D:/libs/sdl2/x86_64-w64-mingw32
if "%LIB%"=="" set LIB=..\..\..\..\build\libgigapets-release-native.a
g++ -std=c++17 -shared -O1 -I%SRC% -I%SRC%/engine -I%SRC%/loaders -I%SRC%/game -I%SDL%/include/SDL2 -I%SDL%/include typed.cpp %LIB% -o typed.dll -L%SDL%/lib -lSDL2 || exit /b 1
