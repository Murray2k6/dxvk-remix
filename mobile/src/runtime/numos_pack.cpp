// The sky's shaders and data inside the library. Takes the place of NUMOS's src/shaders.cpp, which reads them from files.
#include "numos_pack.h"
#include <cstring>
#include <mutex>
#include <set>
#include <zlib.h>
#include "numos/shaders.h"

__asm__(".section .rodata.rpmSkyPack,\"a\",%progbits\n.balign 16\n.globl rpmSkyPack\n.hidden rpmSkyPack\nrpmSkyPack:\n.incbin \"" REMIX_MOBILE_SKY_PACK "\"\n.previous\n");
extern "C" const unsigned char rpmSkyPack[];

namespace numos {
namespace {
const PassBindingInfo kBindings[] = {
#define NUMOS_PASS_BINDING(slot, set, kind, dim, fmt, var) { slot, set, BindingKind::kind, BindingDim::dim, fmt, var },
#include "numos_passes.inc"
};
const PassInfo kPasses[] = {
#define NUMOS_PASS(name, file, hash, lx, ly, lz, push, bBegin, bCount) { #name, file, hash, { lx, ly, lz }, push, kBindings + (bBegin), bCount },
#include "numos_passes.inc"
};
static_assert(sizeof(kPasses) / sizeof(kPasses[0]) == size_t(PassId::Count), "the sky's shaders and submodules/numos are of different versions");

std::mutex g_lock;
std::set<uint32_t> g_wanted;
uint32_t g_loaded = 0;
}

const PassInfo& passInfo(PassId pass) { return kPasses[uint32_t(pass)]; }

std::vector<uint32_t> loadPassSpirv(PassId pass, const std::string&) {
  {
    std::lock_guard<std::mutex> l(g_lock);
    if (!g_wanted.count(uint32_t(pass))) {
      return {};
    }
    ++g_loaded;
  }
  const std::vector<unsigned char> bytes = rpm::unpack(passInfo(pass).spirvFile);
  std::vector<uint32_t> words(bytes.size() / 4);
  std::memcpy(words.data(), bytes.data(), words.size() * 4);
  return words;
}
} // namespace numos

namespace rpm {

std::vector<unsigned char> unpack(const char* name) {
  struct Entry { char name[48]; uint32_t offset, packed, size; };
  uint32_t count; std::memcpy(&count, rpmSkyPack, 4);
  for (uint32_t i = 0; i < count; ++i) {
    Entry e; std::memcpy(&e, rpmSkyPack + 4 + i * sizeof(Entry), sizeof(e));
    if (std::strncmp(e.name, name, sizeof(e.name))) {
      continue;
    }
    std::vector<unsigned char> out(e.size); uLongf size = e.size;
    if (uncompress(out.data(), &size, rpmSkyPack + e.offset, e.packed) != Z_OK || size != e.size) {
      out.clear();
    }
    return out;
  }
  return {};
}

void wantPasses(const std::set<uint32_t>& passes) { std::lock_guard<std::mutex> l(numos::g_lock); numos::g_wanted = passes; numos::g_loaded = 0; }
uint32_t loadedPasses() { std::lock_guard<std::mutex> l(numos::g_lock); return numos::g_loaded; }

} // namespace rpm
