// Reads USD files, text and binary, without the USD library: as much of the format as Remix mods and captures use.
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace rpm::usd {

struct Value {
  enum Kind { None, Bool, Int, Float, String, Asset, Path } kind = None;
  bool array = false; int width = 1;     // numbers in one element: 3 for a float3, 16 for a matrix
  std::vector<int64_t> ints; std::vector<double> floats; std::vector<std::string> strings;

  size_t size() const { return (kind == Float ? floats.size() : kind == Int || kind == Bool ? ints.size() : strings.size()) / size_t(width); }
  double number(size_t i = 0) const { return kind == Float ? (i < floats.size() ? floats[i] : 0) : i < ints.size() ? double(ints[i]) : 0; }
  size_t numbers() const { return kind == Float ? floats.size() : ints.size(); }
  const std::string& text() const { static const std::string empty; return strings.empty() ? empty : strings[0]; }
};

struct Reference { std::string file, prim; };   // no file: a prim of the same stage. No prim: the file's default prim.

struct Prim {
  std::string name, type; bool over = true, active = true, activeKnown = false;
  std::map<std::string, Value> attributes; std::map<std::string, std::vector<std::string>> relationships;
  std::map<std::string, std::string> interpolations;                     // of the primvars
  std::vector<Reference> references; bool referencesReplaced = false;    // "references = ..." leaves out what weaker layers refer to
  std::vector<std::string> removed;                                      // files that "delete references" names
  std::vector<std::unique_ptr<Prim>> children;

  Prim* child(const std::string& n) const { for (auto& c : children) if (c->name == n) return c.get(); return nullptr; }
  const Value* attribute(const std::string& n) const { auto i = attributes.find(n); return i == attributes.end() || i->second.kind == Value::None ? nullptr : &i->second; }
};

struct Layer { Prim root; std::vector<std::string> subLayers; std::string defaultPrim; bool zUp = false; double metersPerUnit = 0.01; };

// The files' paths inside the result are absolute. Null when the file cannot be read, with the reason in error.
std::shared_ptr<Layer> readLayer(const std::string& path, std::string& error);

// A whole scene: its layers and everything that they refer to, laid over each other.
class Stage {
public:
  bool open(const std::string& path, std::string& error);
  const Prim& root() const { return m_root; }
  const Prim* find(const std::string& path) const;
  const std::vector<std::string>& files() const { return m_files; }
  const std::vector<std::string>& problems() const { return m_problems; }

private:
  struct Stack { Prim root; std::string defaultPrim; };
  const Stack* stack(const std::string& path);
  void expand(Prim& prim, const std::string& path, const Stack& context, int depth);
  std::map<std::string, std::unique_ptr<Stack>> m_stacks; std::vector<std::string> m_files, m_problems; Prim m_root;
};

const Prim* findPrim(const Prim& root, const std::string& path);

} // namespace rpm::usd
