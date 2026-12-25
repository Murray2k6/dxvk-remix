#include "usd_layer.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace rpm::usd {
namespace {

using Bad = std::runtime_error;

std::string folderOf(const std::string& path) { const size_t at = path.find_last_of('/'); return at == std::string::npos ? "" : path.substr(0, at + 1); }
// Joins and tidies a path: mods come from Windows, with its backslashes.
std::string absolute(const std::string& folder, std::string file) {
  if (file.empty()) { return file; }
  std::replace(file.begin(), file.end(), '\\', '/');
  if (file[0] != '/') { file = folder + file; }
  std::vector<std::string> parts; size_t at = 0;
  while (at <= file.size()) {
    size_t end = std::min(file.find('/', at), file.size()); std::string part = file.substr(at, end - at); at = end + 1;
    if (part.empty() || part == ".") { continue; }
    if (part == ".." && !parts.empty()) { parts.pop_back(); } else { parts.push_back(part); }
  }
  std::string out; for (auto& p : parts) { out += "/" + p; }
  return out;
}

bool startsWith(const std::string& s, const char* with) { return s.compare(0, std::strlen(with), with) == 0; }

Prim& childOf(Prim& parent, const std::string& name) {
  if (Prim* c = parent.child(name)) { return *c; }
  parent.children.push_back(std::make_unique<Prim>()); parent.children.back()->name = name; return *parent.children.back();
}

// ---------------------------------------------------------------- text

class Text {
public:
  Text(const std::string& s, const std::string& folder) : m_at(s.data()), m_start(s.data()), m_end(s.data() + s.size()), m_folder(folder) { }

  void layer(Layer& out) {
    skip(); if (peek() == '(') { layerMetadata(out); }
    body(out.root, false);
  }

private:
  const char *m_at, *m_start, *m_end; std::string m_folder;

  [[noreturn]] void fail(const char* what) const { throw Bad(std::string(what) + " in line " + std::to_string(1 + std::count(m_start, std::min(m_at, m_end), '\n'))); }
  void skip() {
    for (;;) {
      while (m_at < m_end && (*m_at == ' ' || *m_at == '\t' || *m_at == '\r' || *m_at == '\n' || *m_at == ';' || *m_at == ',')) { ++m_at; }
      if (m_at < m_end && *m_at == '#') { while (m_at < m_end && *m_at != '\n') { ++m_at; } continue; }
      if (m_end - m_at > 1 && m_at[0] == '/' && m_at[1] == '*') { m_at += 2; while (m_end - m_at > 1 && !(m_at[0] == '*' && m_at[1] == '/')) { ++m_at; } m_at = std::min(m_at + 2, m_end); continue; }
      return;
    }
  }
  char peek() { skip(); return m_at < m_end ? *m_at : 0; }
  bool take(char c) { if (peek() != c) { return false; } ++m_at; return true; }
  void need(char c) { if (!take(c)) { fail((std::string("no '") + c + "'").c_str()); } }
  static bool wordChar(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == ':' || c == '.' || c == '-' || (c & 0x80); }
  std::string word() { skip(); const char* from = m_at; while (m_at < m_end && wordChar(*m_at)) { ++m_at; } return std::string(from, m_at); }
  std::string quoted() {
    skip(); const char q = *m_at; const bool three = m_end - m_at > 5 && m_at[1] == q && m_at[2] == q; m_at += three ? 3 : 1; std::string out;
    for (;; ++m_at) {
      if (m_at >= m_end) { fail("a text without an end"); }
      if (*m_at == q && (!three || (m_end - m_at > 2 && m_at[1] == q && m_at[2] == q))) { m_at += three ? 3 : 1; return out; }
      if (*m_at == '\\' && m_at + 1 < m_end) { ++m_at; out += *m_at == 'n' ? '\n' : *m_at == 't' ? '\t' : *m_at; } else { out += *m_at; }
    }
  }
  std::string asset() {
    skip(); const bool three = m_end - m_at > 5 && m_at[1] == '@' && m_at[2] == '@'; m_at += three ? 3 : 1; const char* from = m_at;
    while (m_at < m_end && !(*m_at == '@' && (!three || (m_end - m_at > 2 && m_at[1] == '@' && m_at[2] == '@')))) { ++m_at; }
    std::string out(from, m_at); m_at = std::min(m_at + (three ? 3 : 1), m_end); return absolute(m_folder, out);
  }
  std::string path() { need('<'); const char* from = m_at; while (m_at < m_end && *m_at != '>') { ++m_at; } std::string out(from, m_at); if (m_at < m_end) { ++m_at; } return out; }

  // Numbers go into one list, whatever brackets they are in.
  void values(Value& v, bool whole, int depth) {
    if (depth > 32) { fail("too many brackets"); }
    const char c = peek();
    if (c == '(' || c == '[') {
      ++m_at; const char close = c == '(' ? ')' : ']'; const size_t before = v.kind == Value::Float ? v.floats.size() : v.ints.size();
      while (peek() != close) { if (m_at >= m_end) { fail("a list without an end"); } values(v, whole, depth + 1); }
      ++m_at; if (c == '(') { v.width = int(std::max<size_t>((v.kind == Value::Float ? v.floats.size() : v.ints.size()) - before, 1)); }
      return;
    }
    if (c == '"' || c == '\'') { v.kind = Value::String; v.strings.push_back(quoted()); return; }
    if (c == '@') { v.kind = Value::Asset; v.strings.push_back(asset()); if (peek() == '<') { path(); } return; }
    if (c == '<') { v.kind = Value::Path; v.strings.push_back(path()); return; }
    if (c == '{') { block('{', '}'); return; }
    if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
      char* end; if (whole) { v.kind = Value::Int; v.ints.push_back(std::strtoll(m_at, &end, 10)); } else { v.kind = Value::Float; v.floats.push_back(std::strtod(m_at, &end)); }
      if (end == m_at) { fail("not a number"); } m_at = end; return;
    }
    const std::string w = word();
    if (w == "None" || w == "none") { return; }
    if (w == "true" || w == "false" || w == "True" || w == "False") { v.kind = Value::Bool; v.ints.push_back(w[0] == 't' || w[0] == 'T'); return; }
    if (w == "inf" || w == "nan") { v.kind = Value::Float; v.floats.push_back(0); return; }
    fail("a value that is not understood");
  }
  static bool wholeType(const std::string& t) { return startsWith(t, "int") || startsWith(t, "uint") || startsWith(t, "bool") || startsWith(t, "uchar"); }
  Value value(const std::string& type) {
    Value v; const bool array = type.size() > 2 && type.compare(type.size() - 2, 2, "[]") == 0;
    values(v, wholeType(type), 0); v.array = array;
    if (startsWith(type, "bool")) { v.kind = v.ints.empty() ? v.kind : Value::Bool; }
    if (array && v.kind == Value::None && wholeType(type)) { v.kind = Value::Int; }
    if (startsWith(type, "matrix4")) { v.width = 16; }
    return v;
  }
  void block(char open, char close) { // skips it, texts included
    need(open);
    for (int depth = 1; depth;) {
      const char c = peek(); if (!c) { fail("a block without an end"); }
      if (c == '"' || c == '\'') { quoted(); } else if (c == '@') { asset(); } else { depth += c == open ? 1 : c == close ? -1 : 0; ++m_at; }
    }
  }
  void anything() { const char c = peek(); if (c == '{') { block('{', '}'); } else if (c == '[') { block('[', ']'); } else if (c == '(') { block('(', ')'); } else { Value v; values(v, false, 0); } }

  void layerMetadata(Layer& out) {
    need('(');
    while (peek() != ')') {
      if (peek() == '"') { quoted(); continue; }
      std::string key = word(); if (key.empty()) { fail("a layer setting that is not understood"); }
      if (key == "prepend" || key == "append" || key == "delete" || key == "add") { key = word(); }
      need('=');
      if (key == "subLayers") { need('['); while (peek() != ']') { if (peek() == '(') { block('(', ')'); } else if (peek() == '@') { out.subLayers.push_back(asset()); } else { fail("a layer that is not understood"); } } ++m_at; }
      else if (key == "defaultPrim") { out.defaultPrim = quoted(); }
      else if (key == "upAxis") { out.zUp = quoted() == "Z"; }
      else if (key == "metersPerUnit") { out.metersPerUnit = value("double").number(); }
      else { anything(); }
    }
    ++m_at;
  }

  void primMetadata(Prim& out) {
    need('(');
    while (peek() != ')') {
      if (peek() == '"') { quoted(); continue; }
      std::string key = word(), how; if (key.empty()) { fail("a prim setting that is not understood"); }
      if (key == "prepend" || key == "append" || key == "delete" || key == "add" || key == "reorder") { how = key; key = word(); }
      need('=');
      if (key == "references" || key == "payload") {
        std::vector<Reference> list; const bool many = take('[');
        while (many ? peek() != ']' : list.empty()) {
          Reference r; const char c = peek();
          if (c == '@') { r.file = asset(); if (peek() == '<') { r.prim = path(); } } else if (c == '<') { r.prim = path(); } else { const std::string none = word(); if (none != "None") { fail("a reference that is not understood"); } break; }
          if (peek() == '(') { block('(', ')'); }
          list.push_back(r);
        }
        if (many) { need(']'); }
        if (how == "delete") { for (auto& r : list) { out.removed.push_back(r.file); } }
        else { if (how.empty() && key == "references") { out.referencesReplaced = true; } out.references.insert(how == "prepend" ? out.references.begin() : out.references.end(), list.begin(), list.end()); }
      } else if (key == "active") { out.active = word() == "true"; out.activeKnown = true; }
      else { anything(); }
    }
    ++m_at;
  }

  void prim(Prim& parent, const std::string& specifier) {
    std::string type; if (peek() != '"' && peek() != '\'') { type = word(); }
    Prim& p = childOf(parent, quoted()); if (!type.empty()) { p.type = type; } p.over = specifier == "over";
    if (peek() == '(') { primMetadata(p); }
    need('{'); body(p, true); need('}');
  }

  void body(Prim& out, bool inside) {
    for (;;) {
      const char c = peek(); if (!c || (inside && c == '}')) { return; }
      std::string w = word(); if (w.empty()) { fail("a word was expected"); }
      if (w == "def" || w == "over" || w == "class") { prim(out, w); continue; }
      if (w == "variantSet") { quoted(); need('='); block('{', '}'); continue; }
      if (w == "reorder") { word(); need('='); anything(); continue; }
      std::string how;
      while (w == "custom" || w == "uniform" || w == "varying" || w == "prepend" || w == "append" || w == "add" || w == "delete" || w == "config") { if (w == "prepend" || w == "append" || w == "add" || w == "delete") { how = w; } w = word(); }
      const bool relationship = w == "rel";
      if (!relationship && take('[')) { need(']'); w += "[]"; }
      std::string name = word(); if (name.empty()) { fail("a property without a name"); }
      bool samples = false, connect = false; std::string base = name;
      for (const char* end : { ".timeSamples", ".connect", ".default" }) { const size_t n = std::strlen(end); if (base.size() > n && base.compare(base.size() - n, n, end) == 0) { base.resize(base.size() - n); samples = end[1] == 't'; connect = end[1] == 'c'; } }
      if (take('=')) {
        if (relationship || connect) {
          Value v; values(v, false, 0); if (how != "delete") { auto& to = out.relationships[base]; if (how.empty()) { to.clear(); } to.insert(to.end(), v.strings.begin(), v.strings.end()); }
        } else if (samples) {
          need('{'); bool first = true; // the first one stands for all of them
          while (peek() != '}') { Value time; values(time, false, 0); need(':'); Value v = value(w); if (first && !out.attributes.count(base)) { out.attributes[base] = v; } first = false; }
          ++m_at;
        } else { out.attributes[base] = value(w); }
      }
      if (peek() == '(') {
        ++m_at;
        while (peek() != ')') { if (peek() == '"') { quoted(); continue; } std::string key = word(); if (key.empty()) { fail("a property's setting that is not understood"); } need('='); if (key == "interpolation") { out.interpolations[base] = quoted(); } else { anything(); } }
        ++m_at;
      }
    }
  }
};

// ---------------------------------------------------------------- binary

// One block of LZ4, which USD packs its tables and arrays with.
void unpackBlock(const uint8_t* in, const uint8_t* inEnd, uint8_t*& out, uint8_t* outStart, uint8_t* outEnd) {
  auto length = [&](size_t n) { if (n == 15) { uint8_t b; do { if (in >= inEnd) { throw Bad("a packed block is cut off"); } b = *in++; n += b; } while (b == 255); } return n; };
  while (in < inEnd) {
    const uint8_t token = *in++; size_t literals = length(token >> 4);
    if (literals > size_t(inEnd - in) || literals > size_t(outEnd - out)) { throw Bad("a packed block is damaged"); }
    std::memcpy(out, in, literals); in += literals; out += literals; if (in >= inEnd) { return; }
    if (inEnd - in < 2) { throw Bad("a packed block is cut off"); }
    const size_t back = in[0] | size_t(in[1]) << 8; in += 2; size_t count = length(token & 15) + 4;
    if (!back || back > size_t(out - outStart) || count > size_t(outEnd - out)) { throw Bad("a packed block is damaged"); }
    for (; count; --count, ++out) { *out = out[-ptrdiff_t(back)]; }
  }
}
std::vector<uint8_t> unpack(const uint8_t* in, size_t size, size_t outSize) {
  std::vector<uint8_t> out(outSize); if (!size) { throw Bad("a packed block is empty"); } uint8_t* to = out.data(); const uint8_t* end = in + size; const int chunks = *in++;
  if (!chunks) { unpackBlock(in, end, to, out.data(), out.data() + outSize); }
  else for (int i = 0; i < chunks; ++i) {
    int32_t n; if (end - in < 4) { throw Bad("a packed block is cut off"); } std::memcpy(&n, in, 4); in += 4; if (n < 0 || n > end - in) { throw Bad("a packed block is damaged"); }
    unpackBlock(in, in + n, to, to, out.data() + outSize); in += n;
  }
  out.resize(size_t(to - out.data())); return out;
}
// Whole numbers are stored as steps from the one before, and the most common step takes no room.
template <typename T> std::vector<T> unpackInts(const uint8_t* in, size_t size, size_t count) {
  std::vector<T> out(count); if (!count) { return out; }
  const std::vector<uint8_t> b = unpack(in, size, sizeof(T) + (count * 2 + 7) / 8 + count * sizeof(T)); if (b.size() < sizeof(T) + (count * 2 + 7) / 8) { throw Bad("packed numbers are cut off"); }
  T common; std::memcpy(&common, b.data(), sizeof(T)); const uint8_t* codes = b.data() + sizeof(T); const uint8_t* at = codes + (count * 2 + 7) / 8; const uint8_t* end = b.data() + b.size(); T now = 0;
  auto read = [&](auto zero) { decltype(zero) v; if (size_t(end - at) < sizeof(v)) { throw Bad("packed numbers are cut off"); } std::memcpy(&v, at, sizeof(v)); at += sizeof(v); return T(v); };
  for (size_t i = 0; i < count; ++i) {
    const int code = codes[i / 4] >> (i % 4 * 2) & 3; T step;
    if (sizeof(T) == 4) { step = code == 0 ? common : code == 1 ? read(int8_t()) : code == 2 ? read(int16_t()) : read(int32_t()); }
    else { step = code == 0 ? common : code == 1 ? read(int16_t()) : code == 2 ? read(int32_t()) : read(int64_t()); }
    now = T(std::make_unsigned_t<T>(now) + std::make_unsigned_t<T>(step)); out[i] = now;
  }
  return out;
}

float halfToFloat(uint16_t h) {
  const int e = h >> 10 & 31, m = h & 1023; const float s = h & 0x8000 ? -1.0f : 1.0f;
  return e == 31 ? 0.0f : e ? s * std::ldexp(float(m + 1024), e - 25) : s * std::ldexp(float(m), -24);
}

class Crate {
public:
  Crate(const std::string& s, const std::string& folder) : m(reinterpret_cast<const uint8_t*>(s.data())), m_size(s.size()), m_folder(folder) { }

  void layer(Layer& out) {
    m_version = m[8] << 16 | m[9] << 8 | m[10]; if (m[8] != 0) { throw Bad("a newer binary format"); }
    size_t at = size_t(get<int64_t>(16)); const uint64_t count = get<uint64_t>(at); at += 8; std::map<std::string, std::pair<size_t, size_t>> sections;
    for (uint64_t i = 0; i < count && i < 64; ++i, at += 32) { need(at, 32); char name[17] = {}; std::memcpy(name, m + at, 16); sections[name] = { size_t(get<int64_t>(at + 16)), size_t(get<int64_t>(at + 24)) }; }
    for (const char* n : { "TOKENS", "STRINGS", "FIELDS", "FIELDSETS", "PATHS", "SPECS" }) { if (!sections.count(n)) { throw Bad(std::string("no ") + n); } }
    if (m_version < 0x000400) { throw Bad("a binary format older than 0.4.0"); }
    readTokens(sections["TOKENS"].first); readStrings(sections["STRINGS"].first); readFields(sections["FIELDS"].first); readFieldSets(sections["FIELDSETS"].first); readPaths(sections["PATHS"].first); readSpecs(sections["SPECS"].first, out);
  }

private:
  const uint8_t* m; size_t m_size; std::string m_folder; int m_version = 0;
  std::vector<std::string> m_tokens, m_paths; std::vector<uint32_t> m_strings; std::vector<uint32_t> m_fieldTokens, m_fieldSets; std::vector<uint64_t> m_reps;

  void need(size_t at, size_t n) const { if (at > m_size || n > m_size - at) { throw Bad("the file is cut off"); } }
  template <typename T> T get(size_t at) const { need(at, sizeof(T)); T v; std::memcpy(&v, m + at, sizeof(T)); return v; }
  size_t counted(size_t at) const { const uint64_t n = get<uint64_t>(at); if (n > 1u << 28) { throw Bad("a table is too large"); } return size_t(n); }
  template <typename T> std::vector<T> ints(size_t& at, size_t count) { const size_t size = counted(at); need(at + 8, size); auto out = unpackInts<T>(m + at + 8, size, count); at += 8 + size; return out; }

  void readTokens(size_t at) {
    const size_t count = counted(at), plain = counted(at + 8), packed = counted(at + 16); need(at + 24, packed); const auto b = unpack(m + at + 24, packed, plain);
    for (size_t i = 0; i < b.size() && m_tokens.size() < count;) { const char* s = reinterpret_cast<const char*>(b.data() + i); const size_t n = strnlen(s, b.size() - i); m_tokens.emplace_back(s, n); i += n + 1; }
    if (m_tokens.size() != count) { throw Bad("the names are cut off"); }
  }
  void readStrings(size_t at) { const size_t count = counted(at); need(at + 8, count * 4); for (size_t i = 0; i < count; ++i) { m_strings.push_back(get<uint32_t>(at + 8 + i * 4)); } }
  void readFields(size_t at) {
    const size_t count = counted(at); at += 8; for (int32_t v : ints<int32_t>(at, count)) { m_fieldTokens.push_back(uint32_t(v)); }
    const size_t size = counted(at); need(at + 8, size); const auto b = unpack(m + at + 8, size, count * 8); if (b.size() != count * 8) { throw Bad("the fields are cut off"); } m_reps.resize(count); std::memcpy(m_reps.data(), b.data(), b.size());
  }
  void readFieldSets(size_t at) { const size_t count = counted(at); at += 8; for (int32_t v : ints<int32_t>(at, count)) { m_fieldSets.push_back(uint32_t(v)); } }
  void readPaths(size_t at) {
    m_paths.resize(counted(at)); at += 8; const size_t count = counted(at); at += 8;
    const auto index = ints<int32_t>(at, count), element = ints<int32_t>(at, count), jump = ints<int32_t>(at, count);
    struct Open { size_t at; std::string parent; }; std::vector<Open> open{ { 0, "" } };
    while (!open.empty()) {
      Open o = open.back(); open.pop_back(); std::string parent = o.parent;
      for (size_t i = o.at; i < count;) {
        std::string path; if (parent.empty()) { path = "/"; } else { const int32_t t = element[i]; const std::string& name = token(uint32_t(std::abs(t))); path = t < 0 ? parent + "." + name : parent == "/" ? "/" + name : parent + (startsWith(name, "{") ? "" : "/") + name; }
        if (size_t(index[i]) >= m_paths.size()) { throw Bad("a path is out of range"); } m_paths[size_t(index[i])] = path;
        const int32_t j = jump[i]; const bool child = j > 0 || j == -1, sibling = j >= 0; // -1: only a child, -2: neither, 0: only a sibling
        if (child && sibling) { open.push_back({ i + size_t(j), parent }); }
        if (child) { parent = path; } else if (!sibling) { break; }
        ++i;
      }
    }
  }
  const std::string& token(uint32_t i) const { if (i >= m_tokens.size()) { throw Bad("a name is out of range"); } return m_tokens[i]; }
  const std::string& string(uint32_t i) const { if (i >= m_strings.size()) { throw Bad("a text is out of range"); } return token(m_strings[i]); }
  const std::string& path(uint32_t i) const { if (i >= m_paths.size()) { throw Bad("a path is out of range"); } return m_paths[i]; }

  enum Type { tBool = 1, tUChar, tInt, tUInt, tInt64, tUInt64, tHalf, tFloat, tDouble, tString, tToken, tAsset, tMatrix2d, tMatrix3d, tMatrix4d, tQuatd, tQuatf, tQuath, tVec2d, tVec2f, tVec2h, tVec2i, tVec3d, tVec3f, tVec3h, tVec3i, tVec4d, tVec4f, tVec4h, tVec4i,
    tDictionary, tTokenListOp, tStringListOp, tPathListOp, tReferenceListOp, tIntListOp, tInt64ListOp, tUIntListOp, tUInt64ListOp, tPathVector, tTokenVector, tSpecifier, tPermission, tVariability, tVariantSelectionMap, tTimeSamples, tPayload, tDoubleVector, tLayerOffsetVector, tStringVector, tValueBlock, tValue, tUnregistered, tUnregisteredListOp, tPayloadListOp, tTimeCode };
  static int typeOf(uint64_t rep) { return int(rep >> 48 & 0xff); }
  static bool isArray(uint64_t rep) { return rep >> 63; } static bool isInline(uint64_t rep) { return rep >> 62 & 1; } static bool isPacked(uint64_t rep) { return rep >> 61 & 1; }
  static size_t payload(uint64_t rep) { return size_t(rep & 0xffffffffffffull); }

  // The number type of a vector or matrix, and how many there are.
  static bool shape(int t, char& number, int& width) {
    static const struct { int type; char number; int width; } all[] = { { tBool, 'b', 1 }, { tUChar, 'b', 1 }, { tInt, 'i', 1 }, { tUInt, 'u', 1 }, { tInt64, 'l', 1 }, { tUInt64, 'l', 1 }, { tHalf, 'h', 1 }, { tFloat, 'f', 1 }, { tDouble, 'd', 1 }, { tTimeCode, 'd', 1 }, { tMatrix2d, 'd', 4 }, { tMatrix3d, 'd', 9 }, { tMatrix4d, 'd', 16 }, { tQuatd, 'd', 4 }, { tQuatf, 'f', 4 }, { tQuath, 'h', 4 },
      { tVec2d, 'd', 2 }, { tVec2f, 'f', 2 }, { tVec2h, 'h', 2 }, { tVec2i, 'i', 2 }, { tVec3d, 'd', 3 }, { tVec3f, 'f', 3 }, { tVec3h, 'h', 3 }, { tVec3i, 'i', 3 }, { tVec4d, 'd', 4 }, { tVec4f, 'f', 4 }, { tVec4h, 'h', 4 }, { tVec4i, 'i', 4 } };
    for (auto& s : all) { if (s.type == t) { number = s.number; width = s.width; return true; } }
    return false;
  }
  static size_t bytesOf(char n) { return n == 'b' ? 1 : n == 'h' ? 2 : n == 'l' || n == 'd' ? 8 : 4; }
  void numbers(Value& v, size_t at, char n, size_t count) const {
    const size_t each = bytesOf(n); if (count > m_size) { throw Bad("a list is too long"); } need(at, each * count); const bool real = n == 'f' || n == 'd' || n == 'h'; if (real) { v.floats.reserve(count); } else { v.ints.reserve(count); }
    for (size_t i = 0; i < count; ++i) {
      const uint8_t* p = m + at + i * each;
      switch (n) {
        case 'b': v.ints.push_back(*p); break;
        case 'h': { uint16_t x; std::memcpy(&x, p, 2); v.floats.push_back(double(halfToFloat(x))); break; }
        case 'i': { int32_t x; std::memcpy(&x, p, 4); v.ints.push_back(x); break; }
        case 'u': { uint32_t x; std::memcpy(&x, p, 4); v.ints.push_back(x); break; }
        case 'l': { int64_t x; std::memcpy(&x, p, 8); v.ints.push_back(x); break; }
        case 'f': { float x; std::memcpy(&x, p, 4); v.floats.push_back(double(x)); break; }
        default: { double x; std::memcpy(&x, p, 8); v.floats.push_back(x); break; }
      }
    }
  }

  // Text has the real part of a quaternion first, and this format has it last.
  Value value(uint64_t rep) const {
    Value v = plain(rep); const int t = typeOf(rep);
    if (t == tQuatd || t == tQuatf || t == tQuath) { for (size_t i = 0; i + 3 < v.floats.size(); i += 4) { std::rotate(v.floats.begin() + ptrdiff_t(i), v.floats.begin() + ptrdiff_t(i) + 3, v.floats.begin() + ptrdiff_t(i) + 4); } }
    return v;
  }
  Value plain(uint64_t rep) const {
    Value v; const int t = typeOf(rep); const size_t at = payload(rep); char n; int width;
    if (t == tTimeSamples) { return firstSample(at); }
    if (t == tValue && !isInline(rep)) { return value(get<uint64_t>(at)); }
    v.array = isArray(rep);
    if (t == tString || t == tToken || t == tAsset) {
      v.kind = t == tAsset ? Value::Asset : Value::String; auto one = [&](uint32_t i) { v.strings.push_back(t == tString ? string(i) : t == tAsset ? absolute(m_folder, token(i)) : token(i)); };
      if (!v.array) { one(uint32_t(at)); } else if (at) { size_t from = at; const size_t count = length(from); need(from, count * 4); for (size_t i = 0; i < count; ++i) { one(get<uint32_t>(from + i * 4)); } }
      return v;
    }
    if (t == tTokenVector) { v.kind = Value::String; v.array = true; const size_t count = counted(at); need(at + 8, count * 4); for (size_t i = 0; i < count; ++i) { v.strings.push_back(token(get<uint32_t>(at + 8 + i * 4))); } return v; }
    if (t == tSpecifier || t == tVariability) { v.kind = Value::Int; v.ints.push_back(int64_t(at)); return v; }
    if (!shape(t, n, width)) { return v; }
    v.width = width; v.kind = t == tBool ? Value::Bool : n == 'f' || n == 'd' || n == 'h' ? Value::Float : Value::Int;
    if (!v.array) {
      if (!isInline(rep)) { numbers(v, at, n, size_t(width)); return v; }
      uint32_t bits = uint32_t(at);
      if (width == 1) { // doubles and 64-bit numbers that fit are kept as their 32-bit forms
        if (n == 'f' || n == 'd') { float x; std::memcpy(&x, &bits, 4); v.floats.push_back(double(x)); } else if (n == 'h') { v.floats.push_back(double(halfToFloat(uint16_t(bits)))); } else { v.ints.push_back(n == 'u' ? int64_t(bits) : int64_t(int32_t(bits))); if (n == 'b') { v.ints[0] = bits & 0xff; } }
      } else if (n == 'h' && width == 2) { v.floats = { double(halfToFloat(uint16_t(bits))), double(halfToFloat(uint16_t(bits >> 16))) };
      } else { // small whole numbers, one byte each. A matrix has only its diagonal here.
        const bool matrix = width == 16 || t == tMatrix3d || t == tMatrix2d; const int side = width == 16 ? 4 : width == 9 ? 3 : 2;
        for (int i = 0; i < width; ++i) { const int k = matrix ? (i % (side + 1) == 0 ? i / (side + 1) : -1) : i; const double x = k < 0 ? 0 : double(int8_t(bits >> (8 * k))); if (v.kind == Value::Float) { v.floats.push_back(x); } else { v.ints.push_back(int64_t(x)); } }
      }
      return v;
    }
    if (!at) { return v; }
    size_t from = at; const size_t count = length(from);
    if (!isPacked(rep)) { numbers(v, from, n, count * size_t(width)); return v; }
    if (n == 'i' || n == 'u') { for (int32_t x : const_cast<Crate*>(this)->ints<int32_t>(from, count)) { v.ints.push_back(n == 'u' ? int64_t(uint32_t(x)) : int64_t(x)); } return v; }
    if (n == 'l') { v.ints = const_cast<Crate*>(this)->ints<int64_t>(from, count); return v; }
    const char how = char(get<uint8_t>(from)); ++from; // floats that are whole numbers, or few different ones
    if (how == 'i') { for (int32_t x : const_cast<Crate*>(this)->ints<int32_t>(from, count)) { v.floats.push_back(x); } return v; }
    if (how != 't') { throw Bad("a list that is packed in an unknown way"); }
    const uint32_t few = get<uint32_t>(from); from += 4; Value table; numbers(table, from, n, few); from += few * bytesOf(n);
    for (int32_t x : const_cast<Crate*>(this)->ints<int32_t>(from, count)) { if (uint32_t(x) >= few) { throw Bad("a packed list is damaged"); } v.floats.push_back(table.floats[size_t(x)]); }
    return v;
  }
  // Older files count in 32 bits, and those before 0.5.0 say how many dimensions there are.
  size_t length(size_t& at) const { if (m_version < 0x000500) { at += 4; } if (m_version < 0x000700) { const uint32_t n = get<uint32_t>(at); at += 4; return n; } const size_t n = counted(at); at += 8; return n; }
  Value firstSample(size_t at) const { // where the times are, then where the values are, each as a distance from its own place
    at += size_t(get<int64_t>(at)); at += 8; at += size_t(get<int64_t>(at)); const uint64_t count = get<uint64_t>(at); return count ? value(get<uint64_t>(at + 8)) : Value();
  }

  // Lists of what to put first, last and so on. fn(how, reader) is called for each: 'e' only these, 'a' added, 'p' first, 'l' last, 'd' deleted.
  template <typename F> void listOp(size_t at, F&& fn) const {
    const uint8_t bits = get<uint8_t>(at); ++at; static const struct { int bit; char how; } kinds[] = { { 1, 'e' }, { 2, 'a' }, { 5, 'p' }, { 6, 'l' }, { 3, 'd' }, { 4, 'o' } };
    if (bits & 1) { fn('x', at, size_t(0)); }
    for (auto& k : kinds) { if (bits >> k.bit & 1) { const size_t count = counted(at); at += 8; fn(k.how, at, count); } }
  }
  void references(Prim& p, uint64_t rep, bool payloads) const {
    listOp(payload(rep), [&](char how, size_t& at, size_t count) {
      if (how == 'x') { if (!payloads) { p.referencesReplaced = true; } return; }
      std::vector<Reference> list;
      for (size_t i = 0; i < count; ++i) {
        Reference r; r.file = absolute(m_folder, string(get<uint32_t>(at))); at += 4; const uint32_t to = get<uint32_t>(at); at += 4; r.prim = to < m_paths.size() ? m_paths[to] : ""; if (r.prim == "/") { r.prim.clear(); }
        if (!payloads || m_version >= 0x000800) { at += 16; }
        if (!payloads) { const size_t entries = counted(at); at += 8; for (size_t k = 0; k < entries; ++k) { at += 4; at += size_t(get<int64_t>(at)); at += 8; } }
        list.push_back(r);
      }
      if (how == 'd') { for (auto& r : list) { p.removed.push_back(r.file); } } else if (how != 'o') { p.references.insert(how == 'p' ? p.references.begin() : p.references.end(), list.begin(), list.end()); }
    });
  }
  std::vector<std::string> paths(uint64_t rep) const {
    std::vector<std::string> out; const size_t start = payload(rep);
    if (typeOf(rep) == tPathVector) { const size_t count = counted(start); for (size_t i = 0; i < count; ++i) { out.push_back(path(get<uint32_t>(start + 8 + i * 4))); } return out; }
    if (typeOf(rep) == tPathListOp) { listOp(start, [&](char how, size_t& at, size_t count) { for (size_t i = 0; i < count; ++i, at += 4) { if (how != 'd' && how != 'o' && how != 'x') { out.push_back(path(get<uint32_t>(at))); } } }); }
    return out;
  }

  void readSpecs(size_t at, Layer& out) {
    const size_t count = counted(at); at += 8; const auto where = ints<int32_t>(at, count), sets = ints<int32_t>(at, count), types = ints<int32_t>(at, count);
    enum { sAttribute = 1, sPrim = 6, sRoot = 7, sRelationship = 8 };
    for (size_t i = 0; i < count; ++i) {
      const std::string& full = path(uint32_t(where[i])); if (full.find('{') != std::string::npos) { continue; } // variants
      auto each = [&](auto&& fn) { for (size_t k = size_t(sets[i]); k < m_fieldSets.size() && m_fieldSets[k] != 0xffffffffu; ++k) { const uint32_t f = m_fieldSets[k]; if (f >= m_reps.size()) { throw Bad("a field is out of range"); } fn(token(m_fieldTokens[f]), m_reps[f]); } };
      if (types[i] == sRoot) {
        each([&](const std::string& n, uint64_t rep) {
          if (n == "subLayers") { const size_t from = payload(rep), files = counted(from); for (size_t k = 0; k < files; ++k) { out.subLayers.push_back(absolute(m_folder, string(get<uint32_t>(from + 8 + k * 4)))); } }
          else if (n == "defaultPrim") { out.defaultPrim = value(rep).text(); } else if (n == "upAxis") { out.zUp = value(rep).text() == "Z"; } else if (n == "metersPerUnit") { out.metersPerUnit = value(rep).number(); }
        });
      } else if (types[i] == sPrim) {
        Prim& p = at_(out.root, full);
        each([&](const std::string& n, uint64_t rep) {
          if (n == "typeName") { p.type = value(rep).text(); } else if (n == "specifier") { p.over = value(rep).number() == 1; } else if (n == "active") { p.active = value(rep).number() != 0; p.activeKnown = true; }
          else if (n == "references") { references(p, rep, false); } else if (n == "payload") { if (typeOf(rep) == tPayloadListOp) { references(p, rep, true); } else if (typeOf(rep) == tPayload && !isInline(rep)) { const size_t from = payload(rep); Reference r; r.file = absolute(m_folder, string(get<uint32_t>(from))); const uint32_t to = get<uint32_t>(from + 4); r.prim = to < m_paths.size() && m_paths[to] != "/" ? m_paths[to] : ""; p.references.push_back(r); } }
        });
      } else if (types[i] == sAttribute || types[i] == sRelationship) {
        const size_t dot = full.find('.'); if (dot == std::string::npos) { continue; } Prim& p = at_(out.root, full.substr(0, dot)); const std::string name = full.substr(dot + 1);
        each([&](const std::string& n, uint64_t rep) {
          if (n == "default") { p.attributes[name] = value(rep); } else if (n == "timeSamples") { p.attributes.emplace(name, value(rep)); } else if (n == "interpolation") { p.interpolations[name] = value(rep).text(); }
          else if (n == "targetPaths" || n == "connectionPaths") { p.relationships[name] = paths(rep); }
        });
      }
    }
  }
  static Prim& at_(Prim& root, const std::string& path) { Prim* p = &root; for (size_t a = 1; a < path.size();) { const size_t b = std::min(path.find('/', a), path.size()); p = &childOf(*p, path.substr(a, b - a)); a = b + 1; } return *p; }
};

// ---------------------------------------------------------------- composition

std::unique_ptr<Prim> copyOf(const Prim& p) {
  auto out = std::make_unique<Prim>(); out->name = p.name; out->type = p.type; out->over = p.over; out->active = p.active; out->activeKnown = p.activeKnown; out->attributes = p.attributes; out->relationships = p.relationships; out->interpolations = p.interpolations;
  out->references = p.references; out->referencesReplaced = p.referencesReplaced; out->removed = p.removed; for (auto& c : p.children) { out->children.push_back(copyOf(*c)); }
  return out;
}

// Adds what `weak` says and `strong` does not.
void layUnder(Prim& strong, const Prim& weak) {
  if (strong.type.empty()) { strong.type = weak.type; }
  strong.over &= weak.over; if (!strong.activeKnown) { strong.active = weak.active; strong.activeKnown = weak.activeKnown; }
  for (auto& [k, v] : weak.attributes) { strong.attributes.emplace(k, v); }
  for (auto& [k, v] : weak.relationships) { strong.relationships.emplace(k, v); }
  for (auto& [k, v] : weak.interpolations) { strong.interpolations.emplace(k, v); }
  if (!strong.referencesReplaced) {
    for (auto& r : weak.references) { if (std::find(strong.removed.begin(), strong.removed.end(), r.file) == strong.removed.end()) { strong.references.push_back(r); } }
    strong.referencesReplaced = weak.referencesReplaced;
  }
  strong.removed.insert(strong.removed.end(), weak.removed.begin(), weak.removed.end());
  for (auto& c : weak.children) { if (Prim* own = strong.child(c->name)) { layUnder(*own, *c); } else { strong.children.push_back(copyOf(*c)); } }
}

// Paths inside something that is referred to start at its new place.
void movePaths(Prim& p, const std::string& from, const std::string& to) {
  for (auto& [k, list] : p.relationships) { for (auto& s : list) { if (s.compare(0, from.size(), from) == 0 && (s.size() == from.size() || s[from.size()] == '/' || s[from.size()] == '.')) { s = to + s.substr(from.size()); } } }
  for (auto& c : p.children) { movePaths(*c, from, to); }
}

bool readFile(const std::string& path, std::string& out) {
  FILE* f = std::fopen(path.c_str(), "rb"); if (!f) { return false; }
  char b[65536]; size_t n; while ((n = std::fread(b, 1, sizeof(b), f)) > 0) { out.append(b, n); } std::fclose(f); return true;
}

} // namespace

std::shared_ptr<Layer> readLayer(const std::string& path, std::string& error) {
  std::string data; if (!readFile(path, data)) { error = "cannot be opened"; return nullptr; }
  auto out = std::make_shared<Layer>();
  try {
    if (data.size() > 88 && !data.compare(0, 8, "PXR-USDC")) { Crate(data, folderOf(path)).layer(*out); }
    else if (!data.compare(0, 5, "#usda")) { Text(data, folderOf(path)).layer(*out); }
    else { error = "is not a USD file"; return nullptr; }
  } catch (const std::exception& e) { error = e.what(); return nullptr; }
  return out;
}

const Prim* findPrim(const Prim& root, const std::string& path) {
  const Prim* p = &root;
  for (size_t a = 1; p && a < path.size();) { const size_t b = std::min(path.find('/', a), path.size()); p = p->child(path.substr(a, b - a)); a = b + 1; }
  return p;
}
const Prim* Stage::find(const std::string& path) const { return findPrim(m_root, path); }

// A file and the layers below it, without what they refer to.
const Stage::Stack* Stage::stack(const std::string& path) {
  auto& slot = m_stacks[path]; if (slot) { return slot->root.name == "?" ? nullptr : slot.get(); }
  slot = std::make_unique<Stack>(); Stack& s = *slot; std::vector<std::string> open{ path }; bool first = true;
  while (!open.empty()) {
    const std::string file = open.back(); open.pop_back(); std::string error; auto l = readLayer(file, error);
    if (!l) { m_problems.push_back(file + ": " + error); if (first) { s.root.name = "?"; return nullptr; } continue; }
    m_files.push_back(file); if (first) { s.defaultPrim = l->defaultPrim; }
    layUnder(s.root, l->root); first = false; if (m_files.size() > 20000) { break; }
    for (size_t i = l->subLayers.size(); i-- > 0;) { open.push_back(l->subLayers[i]); }
  }
  return &s;
}

void Stage::expand(Prim& prim, const std::string& path, const Stack& context, int depth) {
  if (depth > 24) { return; }
  while (!prim.references.empty()) {
    const Reference r = prim.references.front(); prim.references.erase(prim.references.begin());
    const Stack* s = r.file.empty() ? &context : stack(r.file); if (!s) { continue; }
    std::string target = r.prim.empty() ? "/" + s->defaultPrim : r.prim; const Prim* p = findPrim(s->root, target);
    if (!p || target == "/") { m_problems.push_back(r.file + ": has no " + (target == "/" ? "default prim" : target)); continue; }
    auto copy = copyOf(*p); movePaths(*copy, target, path); expand(*copy, path, *s, depth + 1); copy->referencesReplaced = false; layUnder(prim, *copy);
  }
  for (auto& c : prim.children) { expand(*c, (path == "/" ? "/" : path + "/") + c->name, context, depth); }
}

bool Stage::open(const std::string& path, std::string& error) {
  m_stacks.clear(); m_files.clear(); m_problems.clear(); m_root = Prim();
  const Stack* s = stack(path); if (!s) { error = m_problems.empty() ? "cannot be read" : m_problems[0]; return false; }
  auto copy = copyOf(s->root); expand(*copy, "/", *s, 0); m_root = std::move(*copy); return true;
}

} // namespace rpm::usd
