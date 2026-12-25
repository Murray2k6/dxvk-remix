#include "image_file.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

#define BCDEC_STATIC
#define BCDEC_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_TGA
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "../../third_party/bcdec/bcdec.h"
#include "../../../include/stb/stb_image.h"
#pragma GCC diagnostic pop

namespace rpm::usd {
namespace {

constexpr uint32_t fourCC(char a, char b, char c, char d) { return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24; }

void halve(Image& i) {
  Image o; o.width = std::max(1u, i.width / 2); o.height = std::max(1u, i.height / 2); o.rgba.resize(size_t(o.width) * o.height * 4);
  for (uint32_t y = 0; y < o.height; ++y) {
    for (uint32_t x = 0; x < o.width; ++x) {
      for (uint32_t k = 0; k < 4; ++k) {
        uint32_t sum = 0;
        for (uint32_t c = 0; c < 4; ++c) { sum += i.rgba[(size_t(std::min(y * 2 + (c >> 1), i.height - 1)) * i.width + std::min(x * 2 + (c & 1), i.width - 1)) * 4 + k]; }
        o.rgba[(size_t(y) * o.width + x) * 4 + k] = uint8_t((sum + 2) / 4);
      }
    }
  }
  i = std::move(o);
}

bool readDds(const std::vector<uint8_t>& b, uint32_t maxSize, Image& out, std::string& error) {
  if (b.size() < 128) { error = "is cut off"; return false; }
  auto u = [&](size_t at) { uint32_t v; std::memcpy(&v, b.data() + at, 4); return v; };
  uint32_t height = u(12), width = u(16); const uint32_t levels = std::max(1u, u(28)), flags = u(80), code = u(84), bits = u(88); uint32_t masks[4] = { u(92), u(96), u(100), u(104) }; size_t at = 128;
  enum { None, BC1, BC2, BC3, BC4, BC5, BC7, Plain } kind = None; uint32_t bytes = 4;
  if (flags & 4) {
    if (code == fourCC('D', 'X', 'T', '1')) { kind = BC1; } else if (code == fourCC('D', 'X', 'T', '2') || code == fourCC('D', 'X', 'T', '3')) { kind = BC2; } else if (code == fourCC('D', 'X', 'T', '4') || code == fourCC('D', 'X', 'T', '5')) { kind = BC3; }
    else if (code == fourCC('A', 'T', 'I', '1') || code == fourCC('B', 'C', '4', 'U')) { kind = BC4; } else if (code == fourCC('A', 'T', 'I', '2') || code == fourCC('B', 'C', '5', 'U')) { kind = BC5; }
    else if (code == fourCC('D', 'X', '1', '0') && b.size() >= 148) {
      const uint32_t f = u(128); at = 148;
      if (f >= 70 && f <= 72) { kind = BC1; } else if (f >= 73 && f <= 75) { kind = BC2; } else if (f >= 76 && f <= 78) { kind = BC3; } else if (f == 79 || f == 80) { kind = BC4; } else if (f == 82 || f == 83) { kind = BC5; } else if (f >= 97 && f <= 99) { kind = BC7; }
      else if (f >= 27 && f <= 29) { kind = Plain; masks[0] = 0xff; masks[1] = 0xff00; masks[2] = 0xff0000; masks[3] = 0xff000000u; } else if (f == 87 || f == 91) { kind = Plain; masks[0] = 0xff0000; masks[1] = 0xff00; masks[2] = 0xff; masks[3] = 0xff000000u; }
      else if (f == 61) { kind = Plain; bytes = 1; masks[0] = masks[1] = masks[2] = 0xff; masks[3] = 0; } else if (f == 49) { kind = Plain; bytes = 2; masks[0] = 0xff; masks[1] = 0xff00; masks[2] = masks[3] = 0; }
      if (kind == None) { error = "has pixel format " + std::to_string(f) + ", which is not supported"; return false; }
    }
  } else if (bits == 8 || bits == 16 || bits == 24 || bits == 32) { kind = Plain; bytes = bits / 8; if (flags & 0x20000) { masks[1] = masks[2] = masks[0]; } if (!(flags & 1)) { masks[3] = 0; } }
  if (kind == None) { error = "has a pixel format that is not supported"; return false; }
  if (!width || !height || width > 16384 || height > 16384) { error = "has an impossible size"; return false; }
  const uint32_t block = kind == BC1 || kind == BC4 ? 8 : 16;
  auto sizeOf = [&](uint32_t w, uint32_t h) { return kind == Plain ? size_t(w) * h * bytes : size_t((w + 3) / 4) * ((h + 3) / 4) * block; };
  for (uint32_t l = 1; l < levels && std::max(width, height) > maxSize && at + sizeOf(width, height) < b.size(); ++l) { at += sizeOf(width, height); width = std::max(1u, width / 2); height = std::max(1u, height / 2); }
  if (at + sizeOf(width, height) > b.size()) { error = "is cut off"; return false; }
  out.width = width; out.height = height; out.rgba.assign(size_t(width) * height * 4, 255); const uint8_t* p = b.data() + at;
  if (kind == Plain) {
    int shift[4]; uint32_t top[4]; for (int k = 0; k < 4; ++k) { shift[k] = 0; uint32_t m = masks[k]; while (m && !(m & 1)) { m >>= 1; ++shift[k]; } top[k] = m; }
    for (size_t i = 0; i < size_t(width) * height; ++i) { uint32_t v = 0; std::memcpy(&v, p + i * bytes, bytes); for (int k = 0; k < 4; ++k) { out.rgba[i * 4 + size_t(k)] = top[k] ? uint8_t(uint64_t((v & masks[k]) >> shift[k]) * 255 / top[k]) : k == 3 ? 255 : 0; } }
    return true;
  }
  for (uint32_t y = 0; y < height; y += 4) {
    for (uint32_t x = 0; x < width; x += 4, p += block) {
      uint8_t px[64]; std::memset(px, 255, sizeof(px));
      if (kind == BC4 || kind == BC5) {
        uint8_t few[32]; if (kind == BC4) { bcdec_bc4(p, few, 4); } else { bcdec_bc5(p, few, 8); }
        for (int i = 0; i < 16; ++i) { px[i * 4] = kind == BC4 ? few[i] : few[i * 2]; px[i * 4 + 1] = kind == BC4 ? few[i] : few[i * 2 + 1]; px[i * 4 + 2] = kind == BC4 ? few[i] : 255; }
      } else if (kind == BC1) { bcdec_bc1(p, px, 16); } else if (kind == BC2) { bcdec_bc2(p, px, 16); } else if (kind == BC3) { bcdec_bc3(p, px, 16); } else { bcdec_bc7(p, px, 16); }
      for (uint32_t j = 0; j < 4 && y + j < height; ++j) { std::memcpy(&out.rgba[(size_t(y + j) * width + x) * 4], px + j * 16, size_t(std::min(4u, width - x)) * 4); }
    }
  }
  return true;
}

} // namespace

bool readImage(const std::string& path, uint32_t maxSize, Image& out, std::string& error) {
  FILE* f = std::fopen(path.c_str(), "rb"); if (!f) { error = "is missing"; return false; }
  std::vector<uint8_t> b; uint8_t part[65536]; size_t n; while ((n = std::fread(part, 1, sizeof(part), f)) > 0) { b.insert(b.end(), part, part + n); } std::fclose(f);
  if (b.size() > 4 && !std::memcmp(b.data(), "DDS ", 4)) { if (!readDds(b, maxSize, out, error)) { return false; } }
  else {
    int w, h, channels; std::unique_ptr<uint8_t, void (*)(void*)> px(b.size() < 1u << 30 ? stbi_load_from_memory(b.data(), int(b.size()), &w, &h, &channels, 4) : nullptr, stbi_image_free);
    if (!px) { error = "is not a picture that can be read"; return false; }
    out.width = uint32_t(w); out.height = uint32_t(h); out.rgba.assign(px.get(), px.get() + size_t(w) * size_t(h) * 4);
  }
  while (std::max(out.width, out.height) > std::max(maxSize, 1u)) { halve(out); }
  return true;
}

bool writeDds(const std::string& path, const Image& image) {
  uint32_t head[32] = {}; head[0] = fourCC('D', 'D', 'S', ' '); head[1] = 124; head[2] = 0x100f; head[3] = image.height; head[4] = image.width; head[5] = image.width * 4; head[7] = 1;
  head[19] = 32; head[20] = 0x41; head[22] = 32; head[23] = 0xff0000; head[24] = 0xff00; head[25] = 0xff; head[26] = 0xff000000u; head[27] = 0x1000;
  std::vector<uint8_t> px = image.rgba; for (size_t i = 0; i + 3 < px.size(); i += 4) { std::swap(px[i], px[i + 2]); }
  FILE* f = std::fopen(path.c_str(), "wb"); if (!f) { return false; }
  const bool ok = std::fwrite(head, 1, sizeof(head), f) == sizeof(head) && std::fwrite(px.data(), 1, px.size(), f) == px.size(); return std::fclose(f) == 0 && ok;
}

} // namespace rpm::usd
