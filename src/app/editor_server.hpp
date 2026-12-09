// editor_server.hpp - `gigaengine --editor`: GigaEditr+ served by the game's own exe on localhost, so the editor needs no export step and no folder pickers.
// The exe carries the editor page, builds the base-game data from the ROM itself (cached in editor_cache/, redone when the ROM or the exe changes)
// and reads / writes the mods folder for the page. Nothing is reachable except from this computer, and only through a random key in the address.
#pragma once
#include <string>

// Starts the server, opens the browser and serves until the window is closed. Returns an exit code (1 if it could not start).
int runEditorServer(const std::string &romPath);
