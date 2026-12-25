// Reads and writes the pictures of Remix mods and captures.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace rpm::usd {

struct Image { uint32_t width = 0, height = 0; std::vector<uint8_t> rgba; };   // four bytes each, top row first

// DDS (BC1 to BC5, BC7 and plain ones), PNG, TGA and JPEG. Takes the largest level of a DDS that is not larger than maxSize, and
// halves the others until they fit.
bool readImage(const std::string& path, uint32_t maxSize, Image& out, std::string& error);
// As the desktop's captures have them: blue first.
bool writeDds(const std::string& path, const Image& image);

} // namespace rpm::usd
