#pragma once
#include <cstdint>
#include <set>
#include <vector>

namespace rpm {
// One file of the sky's pack (tools/build_sky.py). Empty when there is none of that name.
std::vector<unsigned char> unpack(const char* name);

// NUMOS has a shader for every combination of its settings, and a phone needs seconds for one cloud shader. So only the wanted passes
// are handed out, and counted.
void wantPasses(const std::set<uint32_t>& passes);
uint32_t loadedPasses();
} // namespace rpm
