# Parallel, incremental build of the game:   make -j12      (needs w64devkit's make; build.bat gigaengine still works as before)
# The program is three .cpp files compiled apart (GP_SPLIT): a change to one of them, or to a header only it uses, rebuilds just that one.
#   make -j12                  the development build  -> build/gigaengine.exe
#   make -j12 NATIVE=1         ... with what native mods need (padding at every function, exported symbols) -> build/gigaengine-native.exe
#   make -j12 RELEASE=1 NATIVE=1   the release (optimised, no console, native mods on)             -> build/GigaEngine.exe   (package.bat uses this)
#   GPDEBUG=1 adds -g
SDL    ?= D:/libs/sdl2/x86_64-w64-mingw32
CXX    ?= g++
comma  := ,
# the release is built without inlining: every function keeps its own address, so a native mod can replace any of them (it costs little at 30 steps a second)
RELOPT ?= -fno-inline
VARIANT := $(if $(RELEASE),-release)$(if $(NATIVE),-native)
FLAGS  := -std=c++17 -w -DGP_NO_MAIN -DGP_SPLIT $(if $(GPDEBUG),-g) $(if $(NATIVE),-fpatchable-function-entry=16) \
          $(if $(RELEASE),-O2 -DNDEBUG $(RELOPT)) -Isrc/engine -Isrc/loaders -Isrc/game -Ithird_party -I$(SDL)/include
LIBS   := third_party/lua/liblua.a -L$(SDL)/lib -lmingw32 -lopengl32 -lSDL2main -lSDL2 -lmincore -lws2_32 -lshell32
# NATIVE=1: every function starts with padding a native mod (manifest "native") can replace it through, and the exe exports its symbols
# it also writes an import library, build/libgigaengine<variant>.a: a native mod that uses GP_HOOK (src/mods/native_hooks.hpp) links against it
LINK   := $(if $(NATIVE),-Wl$(comma)--export-all-symbols -Wl$(comma)--out-implib$(comma)build/libgigaengine$(VARIANT).a) $(if $(RELEASE),-mwindows -static-libgcc -static-libstdc++)
OBJ    := build/obj$(VARIANT)
OBJS   := $(OBJ)/gigaengine.o $(OBJ)/walk.o $(OBJ)/frontend_demo.o $(OBJ)/editor_server.o $(OBJ)/gigaengine_res.o
EXE    := build/$(if $(RELEASE),GigaEngine$(if $(NATIVE),,-plain),gigaengine$(if $(NATIVE),-native)).exe

# the editor page is carried inside the exe (gigaengine --editor): src/app/editor_page.inc is made from it
src/app/editor_page.inc: modding/GigaEditrPlus.html tools/embed_editor.py
	python tools/embed_editor.py
$(OBJ)/editor_server.o: src/app/editor_page.inc

.DEFAULT_GOAL := all
all: $(EXE)
$(EXE): $(OBJS)
	$(CXX) $(OBJS) $(LIBS) $(LINK) -o $@
$(OBJ)/%.o: src/app/%.cpp
	@mkdir -p $(OBJ)
	$(CXX) $(FLAGS) -MMD -MP -c $< -o $@
# the exe's icon and version details (assets/gigaengine.rc; the icon is made from assets/icon.png by tools/make_icon.py)
$(OBJ)/gigaengine_res.o: assets/gigaengine.rc assets/gigaengine.ico
	@mkdir -p $(OBJ)
	windres assets/gigaengine.rc -O coff -o $@
-include $(OBJS:.o=.d)
clean:
	rm -rf build/obj build/obj-native build/obj-release build/obj-release-native
# make decls: src/mods/native_decls.hpp, a tag for each engine function a native mod can hook (reads the exe a NATIVE=1 build made; see tools/gen_native_decls.py)
decls:
	python tools/gen_native_decls.py $(EXE)
.PHONY: all clean decls
