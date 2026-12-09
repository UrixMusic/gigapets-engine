@echo off
rem Build typed.dll. Needs the same g++ as the game was built with, the game's source folder (SRC) and SDL2.
rem src\mods\native_decls.hpp is made by:  python tools\gen_native_decls.py   (it reads build\GigaEngine.exe, made by  make -j12 RELEASE=1 NATIVE=1 )
if "%SRC%"=="" set SRC=..\..\..\..\src
if "%SDL%"=="" set SDL=D:/libs/sdl2/x86_64-w64-mingw32
g++ -std=c++17 -shared -O1 -I%SRC% -I%SRC%/engine -I%SRC%/loaders -I%SRC%/game -I%SDL%/include/SDL2 -I%SDL%/include typed.cpp -o typed.dll -L%SDL%/lib -lSDL2 || exit /b 1
