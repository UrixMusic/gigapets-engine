@echo off
rem Builds the release and lays out dist\GigaEngine\ (and dist\GigaEngine-v<version>.zip).
rem   GigaEngine\GigaEngine.exe  SDL2.dll  rom\ (empty: the player drops the ROM here)  data\ (saves, settings)  mods\
rem   minipets\ (one .minipet file per kind)  minipet_slot\ (empty: the player copies one file in, then presses C to Zap it in)
rem the release number: it ends up in the zip's name and in the exe's details (assets\gigaengine.rc)
set VERSION=1.3
set OUT=dist\GigaEngine
if exist dist rmdir /s /q dist
mkdir %OUT%\rom %OUT%\data %OUT%\mods %OUT%\minipets %OUT%\minipet_slot || exit /b 1
rem optimised, in three parts built side by side, with what native mods need (padding at every function, exported symbols: see the Makefile)
make -j8 RELEASE=1 NATIVE=1 || exit /b 1
copy /y build\GigaEngine.exe %OUT%\GigaEngine.exe >nul || exit /b 1
copy /y D:\libs\sdl2\x86_64-w64-mingw32\bin\SDL2.dll %OUT%\ >nul
echo Drop your ROM (rom.u7) in the rom folder.> %OUT%\rom\README.txt
echo Put mods here, one folder per mod.> %OUT%\mods\README.txt
rem the mini-pets: every kind, ready to copy into the slot (docs\minipet.md)
rem (the folder is not in git: a fresh clone has none, so the release then ships without spare mini-pets)
if exist minipets\*.minipet copy /y minipets\*.minipet %OUT%\minipets\ >nul
echo Spare mini-pets, one per kind. Copy one into the minipet_slot folder to plug it in.> %OUT%\minipets\README.txt
echo Copy ONE .minipet file from the minipets folder into this folder, then press C in the game to Zap it in.> %OUT%\minipet_slot\README.txt
rem the mod editor: GigaEngine.exe --editor serves it in the browser (the page is inside the exe)
echo @start "" "%%~dp0GigaEngine.exe" --editor> %OUT%\GigaEditr.bat
rem the modding catalog (one page: guide, Lua API, hooks, systems, data records)
python tools\gen_modding_docs.py && copy /y modding\GigaEngine-Modding.html %OUT%\ >nul
if exist mods\testmod rem (the test mod is not shipped)
powershell -NoProfile -Command "Compress-Archive -Path '%OUT%' -DestinationPath dist\GigaEngine-v%VERSION%.zip -Force"
echo Done: dist\GigaEngine-v%VERSION%.zip
