// PC emulators run ARM games through a translator, such as Houdini. Android's graphics library is then PC code, and so are the functions that
// it hands to a layer. ARM code cannot call those. The ARM versions of libGLESv2.so and libEGL.so cross over by themselves, so the wrapper
// calls these, and catches the calls of the game in the game's own libraries. See docs/Emulators.md.
#pragma once
#include <utility>
#include <vector>

namespace rpm {

// Whether a translator runs this library.
bool isTranslated();

// The function of that name on this side of the translator, or null.
void* translatedFunction(const char* name);

// Makes the game's libraries call the second function of each pair in the place of the one with this name. Called again, it covers what the
// game has loaded or looked up since. Returns how many places it changed.
int catchCalls(const std::vector<std::pair<const char*, void*>>& functions);

// Whether the game has loaded or closed a library since the last call.
bool librariesChanged();

} // namespace rpm
