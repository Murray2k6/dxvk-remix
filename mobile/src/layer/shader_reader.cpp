#include "shader_reader.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace rpm {
namespace {

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error(what); }

// ---------------------------------------------------------------- words

struct Token { enum Kind { Name, Number, Sign, End } kind = End; std::string text; };

std::vector<Token> tokenize(const std::string& s) {
  std::vector<Token> out; size_t i = 0;
  auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
  while (i < s.size()) {
    const char c = s[i]; const size_t from = i;
    if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
    if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1])))) {
      const bool hex = c == '0' && i + 1 < s.size() && (s[i + 1] == 'x' || s[i + 1] == 'X');
      while (i < s.size() && (word(s[i]) || s[i] == '.' || (!hex && (s[i] == '+' || s[i] == '-') && (s[i - 1] == 'e' || s[i - 1] == 'E')))) ++i;
      out.push_back({ Token::Number, s.substr(from, i - from) }); continue;
    }
    if (word(c)) { while (i < s.size() && word(s[i])) ++i; out.push_back({ Token::Name, s.substr(from, i - from) }); continue; }
    static const char* const signs[] = { "<<=", ">>=", "##", "++", "--", "&&", "||", "^^", "==", "!=", "<=", ">=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<", ">>" };
    size_t n = 1; for (const char* sign : signs) if (!s.compare(i, std::strlen(sign), sign)) { n = std::strlen(sign); break; }
    out.push_back({ Token::Sign, s.substr(i, n) }); i += n;
  }
  return out;
}

// ---------------------------------------------------------------- preprocessor

class Preprocessor {
public:
  std::vector<Token> run(const std::string& source) {
    std::string text; text.reserve(source.size());
    for (size_t i = 0; i < source.size(); ++i) {                 // comments and continued lines
      if (!source.compare(i, 2, "//")) { while (i < source.size() && source[i] != '\n') ++i; text += '\n'; }
      else if (!source.compare(i, 2, "/*")) { size_t e = source.find("*/", i + 2); if (e == std::string::npos) break; for (size_t k = i; k < e; ++k) if (source[k] == '\n') text += '\n'; text += ' '; i = e + 1; }
      else if (source[i] == '\\' && i + 1 < source.size() && (source[i + 1] == '\n' || source[i + 1] == '\r')) { ++i; if (source[i] == '\r' && i + 1 < source.size() && source[i + 1] == '\n') ++i; }
      else text += source[i];
    }
    define("GL_ES", "1"); define("GL_FRAGMENT_PRECISION_HIGH", "1"); define("__VERSION__", "100");
    std::vector<Token> out, pending; size_t at = 0;
    auto flush = [&] { std::vector<Token> e = expand(pending, 0); out.insert(out.end(), e.begin(), e.end()); pending.clear(); };
    while (at < text.size()) {
      size_t end = text.find('\n', at); if (end == std::string::npos) end = text.size();
      std::string line = text.substr(at, end - at); at = end + 1;
      size_t first = line.find_first_not_of(" \t\r"); if (first == std::string::npos) continue;
      if (line[first] == '#') { flush(); directive(line.substr(first + 1)); continue; }
      if (!active()) continue;
      std::vector<Token> t = tokenize(line); pending.insert(pending.end(), t.begin(), t.end());
    }
    flush();
    return out;
  }

private:
  struct Macro { bool call = false; std::vector<std::string> names; std::vector<Token> body; };
  struct Branch { bool outer, taken, on; };
  std::map<std::string, Macro> m_macros; std::vector<Branch> m_branches;

  void define(const char* name, const char* value) { Macro m; m.body = tokenize(value); m_macros[name] = m; }
  bool active() const { return m_branches.empty() || m_branches.back().on; }

  void directive(const std::string& line) {
    size_t i = 0; while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
    size_t e = i; while (e < line.size() && std::isalpha(static_cast<unsigned char>(line[e]))) ++e;
    const std::string what = line.substr(i, e - i), rest = line.substr(e); std::vector<Token> t = tokenize(rest);
    const std::string name = t.empty() ? "" : t[0].text;
    if (what == "ifdef" || what == "ifndef") { const bool outer = active(), on = outer && (m_macros.count(name) != 0) == (what == "ifdef"); m_branches.push_back({ outer, on, on }); }
    else if (what == "if") { const bool outer = active(), on = outer && condition(t); m_branches.push_back({ outer, on, on }); }
    else if (what == "elif") { if (m_branches.empty()) fail("#elif"); Branch& b = m_branches.back(); b.on = b.outer && !b.taken && condition(t); b.taken |= b.on; }
    else if (what == "else") { if (m_branches.empty()) fail("#else"); Branch& b = m_branches.back(); b.on = b.outer && !b.taken; b.taken = true; }
    else if (what == "endif") { if (m_branches.empty()) fail("#endif"); m_branches.pop_back(); }
    else if (!active()) return;
    else if (what == "version") { if (!name.empty()) define("__VERSION__", name.c_str()); }
    else if (what == "undef") m_macros.erase(name);
    else if (what == "define" && !name.empty()) {
      Macro m; size_t body = 1; const size_t after = rest.find(name) + name.size();
      if (after < rest.size() && rest[after] == '(') { m.call = true; for (body = 2; body < t.size() && t[body].text != ")"; ++body) if (t[body].text != ",") m.names.push_back(t[body].text); ++body; }
      if (body < t.size()) m.body.assign(t.begin() + long(body), t.end());
      m_macros[name] = m;
    }
  }

  std::vector<Token> expand(const std::vector<Token>& in, int depth) const {
    if (depth > 24) return in;
    std::vector<Token> out;
    for (size_t i = 0; i < in.size(); ++i) {
      auto it = in[i].kind == Token::Name ? m_macros.find(in[i].text) : m_macros.end();
      if (it == m_macros.end()) { out.push_back(in[i]); continue; }
      const Macro& m = it->second; std::vector<Token> body = m.body;
      if (m.call) {
        if (i + 1 >= in.size() || in[i + 1].text != "(") { out.push_back(in[i]); continue; }
        std::vector<std::vector<Token>> args(1); int level = 0; size_t k = i + 1;
        for (; k < in.size(); ++k) {
          const std::string& s = in[k].text;
          if (s == "(" && level++ == 0) continue;
          if (s == ")" && --level == 0) break;
          if (s == "," && level == 1) args.emplace_back(); else args.back().push_back(in[k]);
        }
        if (k >= in.size()) fail("a macro call that does not end");
        body.clear();
        for (size_t b = 0; b < m.body.size(); ++b) {
          const auto n = std::find(m.names.begin(), m.names.end(), m.body[b].text); const size_t index = size_t(n - m.names.begin());
          std::vector<Token> piece = n != m.names.end() && index < args.size() ? expand(args[index], depth + 1) : std::vector<Token>{ m.body[b] };
          if (b && m.body[b - 1].text == "##" && !body.empty() && !piece.empty()) { body.back().text += piece[0].text; piece.erase(piece.begin()); }
          if (m.body[b].text != "##") body.insert(body.end(), piece.begin(), piece.end());
        }
        i = k;
      }
      if (body.size() == 1 && body[0].text == it->first) { out.push_back(body[0]); continue; }
      std::vector<Token> e = expand(body, depth + 1); out.insert(out.end(), e.begin(), e.end());
    }
    return out;
  }

  bool condition(std::vector<Token> t) const {
    std::vector<Token> plain;
    for (size_t i = 0; i < t.size(); ++i) {
      if (t[i].text != "defined") { plain.push_back(t[i]); continue; }
      const bool bracket = i + 1 < t.size() && t[i + 1].text == "("; const size_t n = i + (bracket ? 2 : 1); if (n >= t.size()) fail("defined");
      plain.push_back({ Token::Number, m_macros.count(t[n].text) ? "1" : "0" }); i = n + (bracket ? 1 : 0);
    }
    plain = expand(plain, 0); size_t at = 0; return value(plain, at, 0) != 0;
  }
  static long value(const std::vector<Token>& t, size_t& at, int level) {
    static const std::vector<std::vector<std::string>> levels = { { "||" }, { "&&" }, { "|" }, { "^" }, { "&" }, { "==", "!=" }, { "<", ">", "<=", ">=" }, { "<<", ">>" }, { "+", "-" }, { "*", "/", "%" } };
    if (level == int(levels.size())) {
      if (at >= t.size()) fail("#if");
      const Token& k = t[at++];
      if (k.text == "!") return !value(t, at, level);
      if (k.text == "-") return -value(t, at, level);
      if (k.text == "+") return value(t, at, level);
      if (k.text == "~") return ~value(t, at, level);
      if (k.text == "(") { long v = value(t, at, 0); ++at; return v; }
      return k.kind == Token::Number ? std::strtol(k.text.c_str(), nullptr, 0) : 0;
    }
    long a = value(t, at, level + 1);
    while (at < t.size() && std::find(levels[size_t(level)].begin(), levels[size_t(level)].end(), t[at].text) != levels[size_t(level)].end()) {
      const std::string op = t[at++].text; const long b = value(t, at, level + 1);
      a = op == "||" ? a || b : op == "&&" ? a && b : op == "|" ? a | b : op == "^" ? a ^ b : op == "&" ? a & b : op == "==" ? a == b : op == "!=" ? a != b : op == "<" ? a < b : op == ">" ? a > b
        : op == "<=" ? a <= b : op == ">=" ? a >= b : op == "<<" ? a << b : op == ">>" ? a >> b : op == "+" ? a + b : op == "-" ? a - b : op == "*" ? a * b : !b ? 0 : op == "/" ? a / b : a % b;
    }
    return a;
  }
};

// ---------------------------------------------------------------- types, values and the tree

struct Type { enum Base { Void, Float, Int, Uint, Bool, Sampler, Struct } base = Void; int rows = 1, cols = 1; std::string name; int array = 0; };   // array: elements, 0 for none

bool builtinType(const std::string& s, Type& t) {
  static const std::unordered_map<std::string, Type> types = [] {
    std::unordered_map<std::string, Type> m; auto add = [&](const std::string& n, Type::Base b, int r = 1, int c = 1) { Type x; x.base = b; x.rows = r; x.cols = c; x.name = n; m[n] = x; };
    add("void", Type::Void); add("float", Type::Float); add("int", Type::Int); add("uint", Type::Uint); add("bool", Type::Bool);
    for (int i = 2; i <= 4; ++i) { const std::string n = std::to_string(i); add("vec" + n, Type::Float, i); add("ivec" + n, Type::Int, i); add("uvec" + n, Type::Uint, i); add("bvec" + n, Type::Bool, i); add("mat" + n, Type::Float, i, i);
      for (int k = 2; k <= 4; ++k) add("mat" + n + "x" + std::to_string(k), Type::Float, k, i); }
    for (const char* n : { "sampler2D", "sampler3D", "samplerCube", "sampler2DArray", "samplerCubeArray", "sampler2DShadow", "samplerCubeShadow", "sampler2DArrayShadow", "samplerExternalOES", "isampler2D", "usampler2D", "samplerBuffer", "isamplerBuffer", "usamplerBuffer", "usampler2DArray", "isampler2DArray", "usampler3D", "isampler3D" }) add(n, Type::Sampler);
    return m;
  }();
  auto it = types.find(s); if (it == types.end()) return false; t = it->second; return true;
}

// Compilers use one variable for many unrelated things, so each number has its own history: whether it is known, and the uniforms it was
// made from, one bit each.
struct Value {
  Type type; double v[16] = {}; uint64_t deps[16] = {}; uint32_t lost = 0;
  std::string sampler; std::vector<Value> parts;                             // elements of an array, or members of a struct
  int count() const { return type.rows * type.cols; }
  bool known() const { return !(lost & ((1u << count()) - 1)); }
  uint64_t allDeps() const { uint64_t d = 0; for (int i = 0; i < count(); ++i) d |= deps[i]; return d; }
  void take(int i, const Value& from, int k) { v[i] = from.v[k]; deps[i] = from.deps[k]; lost = (lost & ~(1u << i)) | (((from.lost >> k) & 1u) << i); }
  void mix(int i, const Value& from, int k) { deps[i] |= from.deps[k]; lost |= ((from.lost >> k) & 1u) << i; }
  void mixAll(uint64_t d, bool gone) { for (int i = 0; i < count(); ++i) deps[i] |= d; if (gone) lost |= 0xffffu; }
};

struct Node;
using NodePtr = std::unique_ptr<Node>;
struct Node {
  enum Kind { Number, Name, Index, Member, Call, Unary, Postfix, Binary, Assign, Choose, Comma, Declare, Expression, Block, If, For, While, DoWhile, Return, Discard, Break, Continue, Switch, Nothing } kind = Nothing;
  std::string text; double number = 0; Type type; std::vector<NodePtr> kids;
};
struct Parameter { Type type; std::string name; bool out = false, in = true; };
struct Function { Type type; std::vector<Parameter> parameters; NodePtr body; };
struct Global { Type type; std::string name, path; enum Role { Plain, Uniform, In, Out } role = Plain; NodePtr init; };   // path: the name for GL

struct Shader {
  std::multimap<std::string, Function> functions; std::vector<Global> globals; std::unordered_map<std::string, size_t> byName;
  std::map<std::string, std::vector<Parameter>> structs; bool discards = false, clipDistances = false;
};

// ---------------------------------------------------------------- parser

class Parser {
public:
  Parser(std::vector<Token> tokens, Shader& shader) : m_t(std::move(tokens)), m_s(shader) { m_t.push_back({}); }
  void run() { while (peek().kind != Token::End) global(); }

private:
  std::vector<Token> m_t; size_t m_at = 0; Shader& m_s;
  const Token& peek(size_t n = 0) const { return m_t[std::min(m_at + n, m_t.size() - 1)]; }
  bool is(const char* s, size_t n = 0) const { return peek(n).text == s && peek(n).kind != Token::End; }
  bool take(const char* s) { if (!is(s)) return false; ++m_at; return true; }
  void expect(const char* s) { if (!take(s)) fail(std::string("expected ") + s + " before " + peek().text); }
  std::string name() { if (peek().kind != Token::Name) fail("expected a name before " + peek().text); return m_t[m_at++].text; }
  void skipBrackets() { int level = 0; do { if (is("(")) ++level; if (is(")")) --level; if (peek().kind == Token::End) fail("open bracket"); ++m_at; } while (level); }

  struct Qualifiers { Global::Role role = Global::Plain; bool out = false, in = true, any = false; };
  Qualifiers qualifiers() {
    Qualifiers q;
    for (;; q.any = true) {
      const std::string& s = peek().text;
      if (s == "uniform") q.role = Global::Uniform; else if (s == "in" || s == "attribute") q.role = Global::In;
      else if (s == "varying") q.role = Global::Out;             // Out in a vertex shader and In in a fragment shader; the linker below knows which
      else if (s == "out") { q.role = Global::Out; q.out = true; q.in = false; } else if (s == "inout") q.out = true; else if (s == "buffer") fail("storage buffers");
      else if (s == "layout" && is("(", 1)) { ++m_at; skipBrackets(); continue; }
      else if (s != "highp" && s != "mediump" && s != "lowp" && s != "const" && s != "flat" && s != "smooth" && s != "noperspective" && s != "centroid" && s != "sample" && s != "invariant" && s != "precise" && s != "patch" && s != "coherent" && s != "volatile" && s != "restrict" && s != "readonly" && s != "writeonly") return q;
      ++m_at;
    }
  }
  bool typeAhead(size_t n = 0) const { Type t; return peek(n).kind == Token::Name && (builtinType(peek(n).text, t) || m_s.structs.count(peek(n).text)); }
  Type type() {
    Type t; const std::string n = name();
    if (!builtinType(n, t)) { if (!m_s.structs.count(n)) fail("unknown type " + n); t.base = Type::Struct; t.name = n; }
    t.array = arraySize(); return t;
  }
  int arraySize() {
    if (!take("[")) return 0;
    if (take("]")) return -1;                                    // the initializer says how many
    NodePtr n = ternary(); expect("]"); return std::max(1, constant(*n));
  }
  int constant(const Node& n) const {
    if (n.kind == Node::Number) return int(n.number);
    if (n.kind == Node::Name) { auto it = m_s.byName.find(n.text); if (it != m_s.byName.end() && m_s.globals[it->second].init) return constant(*m_s.globals[it->second].init); }
    if (n.kind == Node::Binary) { const int a = constant(*n.kids[0]), b = constant(*n.kids[1]); return n.text == "+" ? a + b : n.text == "-" ? a - b : n.text == "*" ? a * b : n.text == "/" && b ? a / b : 1; }
    if (n.kind == Node::Call && n.kids.size() == 1) return constant(*n.kids[0]);
    fail("an array size that is not a number");
  }
  std::vector<Parameter> members() {
    std::vector<Parameter> out; expect("{");
    while (!take("}")) {
      qualifiers(); const Type t = type();
      do { Parameter p; p.type = t; p.name = name(); if (int n = arraySize()) p.type.array = n; out.push_back(p); } while (take(","));
      expect(";");
    }
    return out;
  }
  void add(Global g) { m_s.byName[g.name] = m_s.globals.size(); m_s.globals.push_back(std::move(g)); }

  void global() {
    if (take(";")) return;
    if (take("precision")) { while (!take(";")) ++m_at; return; }
    const Qualifiers q = qualifiers();
    if (take(";")) return;                                       // layout(...) in;
    if (take("struct")) {
      const std::string n = name(); m_s.structs[n] = members();
      if (!is(";")) { Global g; g.type.base = Type::Struct; g.type.name = n; g.role = q.role; g.name = g.path = name(); g.type.array = arraySize(); add(std::move(g)); }
      expect(";"); return;
    }
    if (peek().kind == Token::Name && is("{", 1)) {              // a block. GL names its members with the block, not with the instance.
      const std::string block = name(); std::vector<Parameter> list = members();
      if (is(";")) { for (Parameter& p : list) { Global g; g.type = p.type; g.name = p.name; g.path = p.name; g.role = q.role; add(std::move(g)); } }
      else { m_s.structs[block] = list; Global g; g.type.base = Type::Struct; g.type.name = block; g.name = name(); g.path = block; g.role = q.role; g.type.array = arraySize(); add(std::move(g)); }
      expect(";"); return;
    }
    if (q.any && peek().kind == Token::Name && !typeAhead()) { while (!take(";")) ++m_at; return; }   // invariant gl_Position;
    const Type t = type(); const std::string n = name();
    if (take("(")) {
      Function f; f.type = t;
      while (!take(")")) {
        const Qualifiers pq = qualifiers(); Parameter p; p.type = type(); p.in = pq.in; p.out = pq.out;
        if (p.type.base == Type::Void) { expect(")"); break; }
        if (peek().kind == Token::Name) p.name = name();
        if (int k = arraySize()) p.type.array = k;
        f.parameters.push_back(p); take(",");
      }
      if (take(";")) return;
      f.body = block(); m_s.functions.emplace(n, std::move(f)); return;
    }
    for (std::string next = n;; next = name()) {
      Global g; g.type = t; g.name = g.path = next; g.role = q.role; if (int k = arraySize()) g.type.array = k;
      if (take("=")) g.init = initializer();
      add(std::move(g)); if (!take(",")) break;
    }
    expect(";");
  }

  NodePtr make(Node::Kind k, std::string text = "") { auto n = std::make_unique<Node>(); n->kind = k; n->text = std::move(text); return n; }
  NodePtr initializer() { if (!is("{")) return assignment(); fail("an initializer list"); }

  NodePtr block() { expect("{"); NodePtr b = make(Node::Block); while (!take("}")) { if (peek().kind == Token::End) fail("open block"); b->kids.push_back(statement()); } return b; }
  NodePtr declaration() {
    qualifiers(); const Type t = type(); NodePtr list = make(Node::Comma, "declare");
    do { NodePtr d = make(Node::Declare); d->type = t; d->text = name(); if (int k = arraySize()) d->type.array = k; if (take("=")) d->kids.push_back(initializer()); list->kids.push_back(std::move(d)); } while (take(","));
    expect(";"); return list;
  }
  bool declares() const {
    static const std::set<std::string> words = { "const", "highp", "mediump", "lowp", "precise", "invariant" };
    return words.count(peek().text) || (typeAhead() && (peek(1).kind == Token::Name || is("[", 1)));
  }
  NodePtr statement() {
    if (is("{")) return block();
    if (take(";")) return make(Node::Nothing);
    if (take("precision")) { while (!take(";")) ++m_at; return make(Node::Nothing); }
    if (take("if")) { NodePtr n = make(Node::If); expect("("); n->kids.push_back(expression()); expect(")"); n->kids.push_back(statement()); if (take("else")) n->kids.push_back(statement()); return n; }
    if (take("for")) {
      NodePtr n = make(Node::For); expect("("); if (take(";")) n->kids.push_back(make(Node::Nothing)); else if (declares()) n->kids.push_back(declaration()); else { n->kids.push_back(expression()); expect(";"); }
      if (is(";")) { n->kids.push_back(make(Node::Number)); n->kids.back()->number = 1; } else n->kids.push_back(expression()); expect(";");
      n->kids.push_back(is(")") ? make(Node::Nothing) : expression()); expect(")"); n->kids.push_back(statement()); return n;
    }
    if (take("while")) { NodePtr n = make(Node::While); expect("("); n->kids.push_back(expression()); expect(")"); n->kids.push_back(statement()); return n; }
    if (take("do")) { NodePtr n = make(Node::DoWhile); n->kids.push_back(statement()); expect("while"); expect("("); n->kids.push_back(expression()); expect(")"); expect(";"); return n; }
    if (take("switch")) {
      // The first child is the value. After it come the labels, each a Number node (or Nothing for default), and the statements between them.
      NodePtr n = make(Node::Switch); expect("("); n->kids.push_back(expression()); expect(")"); expect("{");
      while (!take("}")) {
        if (take("case")) { NodePtr l = make(Node::Expression, "case"); l->kids.push_back(ternary()); expect(":"); n->kids.push_back(std::move(l)); }
        else if (take("default")) { expect(":"); n->kids.push_back(make(Node::Expression, "default")); }
        else n->kids.push_back(statement());
      }
      return n;
    }
    if (take("return")) { NodePtr n = make(Node::Return); if (!is(";")) n->kids.push_back(expression()); expect(";"); return n; }
    if (take("discard")) { expect(";"); m_s.discards = true; return make(Node::Discard); }
    if (take("break")) { expect(";"); return make(Node::Break); }
    if (take("continue")) { expect(";"); return make(Node::Continue); }
    if (declares()) return declaration();
    NodePtr n = expression(); expect(";"); return n;
  }

  NodePtr expression() { NodePtr a = assignment(); if (!is(",")) return a; NodePtr c = make(Node::Comma); c->kids.push_back(std::move(a)); while (take(",")) c->kids.push_back(assignment()); return c; }
  NodePtr assignment() {
    NodePtr a = ternary(); static const std::set<std::string> ops = { "=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=" };
    if (peek().kind != Token::Sign || !ops.count(peek().text)) return a;
    NodePtr n = make(Node::Assign, m_t[m_at++].text); n->kids.push_back(std::move(a)); n->kids.push_back(assignment()); return n;
  }
  NodePtr ternary() {
    NodePtr a = binary(0); if (!take("?")) return a;
    NodePtr n = make(Node::Choose); n->kids.push_back(std::move(a)); n->kids.push_back(expression()); expect(":"); n->kids.push_back(assignment()); return n;
  }
  NodePtr binary(size_t level) {
    static const std::vector<std::set<std::string>> levels = { { "||" }, { "^^" }, { "&&" }, { "|" }, { "^" }, { "&" }, { "==", "!=" }, { "<", ">", "<=", ">=" }, { "<<", ">>" }, { "+", "-" }, { "*", "/", "%" } };
    if (level == levels.size()) return unary();
    NodePtr a = binary(level + 1);
    while (peek().kind == Token::Sign && levels[level].count(peek().text)) { NodePtr n = make(Node::Binary, m_t[m_at++].text); n->kids.push_back(std::move(a)); n->kids.push_back(binary(level + 1)); a = std::move(n); }
    return a;
  }
  NodePtr unary() {
    for (const char* s : { "-", "+", "!", "~", "++", "--" }) if (is(s)) { ++m_at; NodePtr n = make(Node::Unary, s); n->kids.push_back(unary()); return n; }
    return postfix();
  }
  NodePtr postfix() {
    NodePtr a;
    if (take("(")) { a = expression(); expect(")"); }
    else if (peek().kind == Token::Number) {
      a = make(Node::Number); std::string s = m_t[m_at++].text; const bool hex = s.size() > 1 && (s[1] == 'x' || s[1] == 'X');
      const bool u = s.back() == 'u' || s.back() == 'U', real = !hex && (s.find_first_of(".eEfF") != std::string::npos);
      builtinType(real ? "float" : u ? "uint" : "int", a->type); a->number = real ? std::strtod(s.c_str(), nullptr) : double(std::strtoull(s.c_str(), nullptr, 0));
    } else if (peek().kind == Token::Name) {
      std::string n; Type t;
      if (typeAhead()) { t = type(); n = t.name; } else n = name();
      if (take("(")) { a = make(Node::Call, n); a->type = t; while (!take(")")) { if (take("void")) continue; a->kids.push_back(assignment()); if (!is(")")) expect(","); } }
      else if (n == "true" || n == "false") { a = make(Node::Number); builtinType("bool", a->type); a->number = n == "true"; }
      else a = make(Node::Name, n);
    } else fail("did not expect " + peek().text);
    for (;;) {
      if (take("[")) { NodePtr n = make(Node::Index); n->kids.push_back(std::move(a)); n->kids.push_back(expression()); expect("]"); a = std::move(n); }
      else if (take(".")) { NodePtr n = make(Node::Member, name()); if (take("(")) { expect(")"); } n->kids.push_back(std::move(a)); a = std::move(n); }
      else if (is("++") || is("--")) { NodePtr n = make(Node::Postfix, m_t[m_at++].text); n->kids.push_back(std::move(a)); a = std::move(n); }
      else return a;
    }
  }
};

// ---------------------------------------------------------------- running it

struct Fetch { std::string sampler; Value uv; };
struct Sampled { std::map<std::string, std::array<double, 4>> color; };      // what a texture returns; gray and opaque when it is not listed

class Machine {
public:
  Machine(const Shader& s, const ShaderReader::Uniforms& u, std::vector<std::string>& names) : m_s(s), m_uniforms(u), m_names(names) {}

  std::unordered_map<std::string, Value> globals; std::vector<Fetch> fetches; const Sampled* textures = nullptr;
  bool discarded = false, maybeDiscarded = false; uint64_t discardDeps = 0;
  std::string watched; Value multiplied;                                     // the vector that the shader multiplied with this matrix

  void run() {
    m_steps = 0;
    for (const Global& g : m_s.globals) if (g.role != Global::Uniform && !globals.count(g.name)) { Value v = g.init ? convert(eval(*g.init), g.type) : zero(g.type); globals[g.name] = std::move(v); }
    for (const char* n : { "gl_Position", "gl_FragColor", "gl_FragCoord" }) if (!globals.count(n)) { Type t; builtinType("vec4", t); globals[n] = zero(t); }
    if (m_s.clipDistances) for (const char* n : { "gl_ClipDistance", "gl_CullDistance" }) { Type t; builtinType("float", t); t.array = 8; globals[n] = zero(t); }
    if (!globals.count("gl_FragData")) { Type t; builtinType("vec4", t); t.array = 8; globals["gl_FragData"] = zero(t); }
    Type b, i, f, v2; builtinType("bool", b); builtinType("int", i); builtinType("float", f); builtinType("vec2", v2);
    Value front = zero(b); front.v[0] = 1; globals["gl_FrontFacing"] = front; globals["gl_VertexID"] = zero(i); globals["gl_InstanceID"] = zero(i); globals["gl_PointSize"] = zero(f); globals["gl_FragDepth"] = zero(f); globals["gl_PointCoord"] = zero(v2);
    auto it = m_s.functions.find("main"); if (it == m_s.functions.end()) fail("no main");
    m_scopes.assign(1, {}); exec(*it->second.body);
  }

  Value zero(const Type& t) const {
    Value v; v.type = t;
    if (t.array) { if (t.array < 0) fail("an array without a size"); Type e = t; e.array = 0; v.parts.assign(size_t(std::min(t.array, 512)), zero(e)); }
    else if (t.base == Type::Struct) for (const Parameter& p : m_s.structs.at(t.name)) v.parts.push_back(zero(p.type));
    return v;
  }

private:
  enum Flow { Next, Broke, Continued, Returned };
  struct Place { Value* value = nullptr; int count = 0, at[4] = {}; };          // count: components of a vector, 0 for the whole value
  const Shader& m_s; const ShaderReader::Uniforms& m_uniforms; std::vector<std::string>& m_names;
  std::vector<std::vector<std::pair<std::string, Value>>> m_scopes; Value m_result; int m_depth = 0, m_steps = 0; std::unordered_map<std::string, Value> m_loaded;

  void step() { if (++m_steps > 200000) fail("too long to follow"); }

  // ---- uniforms, read when they are used
  uint64_t dependency(const std::string& path) {
    size_t i = size_t(std::find(m_names.begin(), m_names.end(), path) - m_names.begin()); if (i == m_names.size()) m_names.push_back(path);
    return 1ull << std::min<size_t>(i, 63);
  }
  Value load(const Type& t, const std::string& path) {
    auto known = m_loaded.find(path); if (known != m_loaded.end()) return known->second;
    Value v; v.type = t;
    if (t.array) { Type e = t; e.array = 0; for (int i = 0; i < std::min(t.array, 512); ++i) v.parts.push_back(load(e, path + "[" + std::to_string(i) + "]")); }
    else if (t.base == Type::Struct) for (const Parameter& p : m_s.structs.at(t.name)) v.parts.push_back(load(p.type, path + "." + p.name));
    else if (t.base == Type::Sampler) v.sampler = path;
    else { float f[16] = {}; const uint64_t d = dependency(path); const bool have = m_uniforms(path, f, v.count()); for (int i = 0; i < v.count(); ++i) v.v[i] = f[i]; v.mixAll(d, !have); }
    return m_loaded[path] = v;
  }
  // The name for GL of an expression such as lights[2].color, or false when it is not part of a uniform.
  bool uniformPath(const Node& n, std::string& path, Type& t) {
    if (n.kind == Node::Name) {
      if (findLocal(n.text)) return false;
      auto it = m_s.byName.find(n.text); if (it == m_s.byName.end() || m_s.globals[it->second].role != Global::Uniform) return false;
      path = m_s.globals[it->second].path; t = m_s.globals[it->second].type; return true;
    }
    if (n.kind == Node::Index && uniformPath(*n.kids[0], path, t) && t.array) {
      const Value i = eval(*n.kids[1]); if (!i.known()) return false;
      path += "[" + std::to_string(int(std::min(std::max(i.v[0], 0.0), double(t.array - 1)))) + "]"; t.array = 0; return true;
    }
    if (n.kind == Node::Member && uniformPath(*n.kids[0], path, t) && !t.array && t.base == Type::Struct)
      for (const Parameter& p : m_s.structs.at(t.name)) if (p.name == n.text) { path += "." + p.name; t = p.type; return true; }
    return false;
  }

  Value* findLocal(const std::string& n) { for (size_t s = m_scopes.size(); s-- > 0;) for (size_t i = m_scopes[s].size(); i-- > 0;) if (m_scopes[s][i].first == n) return &m_scopes[s][i].second; return nullptr; }
  Value* find(const std::string& n) { if (Value* v = findLocal(n)) return v; auto it = globals.find(n); return it == globals.end() ? nullptr : &it->second; }

  static int swizzle(const std::string& s, int* at) {
    static const char* const sets[] = { "xyzw", "rgba", "stpq" }; if (s.size() > 4) fail("." + s);
    for (const char* set : sets) { size_t i = 0; for (; i < s.size(); ++i) { const char* p = std::strchr(set, s[i]); if (!p) break; at[i] = int(p - set); } if (i == s.size()) return int(i); }
    fail("." + s);
  }
  Place place(const Node& n) {
    Place p;
    if (n.kind == Node::Name) { p.value = find(n.text); if (!p.value) fail("unknown name " + n.text); return p; }
    if (n.kind == Node::Index) {
      p = place(*n.kids[0]); const Value index = eval(*n.kids[1]); int i = index.known() ? int(index.v[0]) : 0; i = std::max(i, 0);
      if (p.count) { const int k = p.at[std::min(i, p.count - 1)]; p.count = 1; p.at[0] = k; return p; }
      if (p.value->type.array) { if (!index.known()) spoil(p.value->parts[0]); p.value = &p.value->parts[std::min(size_t(i), p.value->parts.size() - 1)]; return p; }
      if (p.value->type.cols > 1) { const int rows = p.value->type.rows; i = std::min(i, p.value->type.cols - 1); p.count = rows; for (int k = 0; k < rows; ++k) p.at[k] = i * rows + k; return p; }
      p.count = 1; p.at[0] = std::min(i, p.value->type.rows - 1); return p;
    }
    if (n.kind == Node::Member) {
      p = place(*n.kids[0]);
      if (!p.count && p.value->type.base == Type::Struct) { const auto& list = m_s.structs.at(p.value->type.name); for (size_t i = 0; i < list.size(); ++i) if (list[i].name == n.text) { p.value = &p.value->parts[i]; return p; } fail("no member " + n.text); }
      int at[4]; const int k = swizzle(n.text, at); Place q; q.value = p.value; q.count = k; for (int i = 0; i < k; ++i) q.at[i] = p.count ? p.at[std::min(at[i], p.count - 1)] : at[i]; return q;
    }
    fail("cannot be assigned to");
  }
  static Value read(const Place& p) {
    if (!p.count) return *p.value;
    Value v; v.type = p.value->type; v.type.rows = p.count; v.type.cols = 1; for (int i = 0; i < p.count; ++i) v.take(i, *p.value, p.at[i]); return v;
  }
  void write(const Place& p, const Value& v) {
    if (!p.count) { *p.value = p.value->type.array || p.value->type.base == Type::Struct ? v : convert(v, p.value->type); return; }
    const Value c = convert(v, [&] { Type t = p.value->type; t.rows = p.count; t.cols = 1; return t; }()); for (int i = 0; i < p.count; ++i) p.value->take(p.at[i], c, i);
  }
  static double whole(double x, Type::Base to) {
    if (to == Type::Bool) return x != 0;
    if (to != Type::Int && to != Type::Uint) return x;
    if (!std::isfinite(x)) return 0;
    const int64_t i = int64_t(std::max(std::min(x, 9e18), -9e18)); return to == Type::Int ? double(int32_t(uint32_t(uint64_t(i)))) : double(uint32_t(uint64_t(i)));
  }
  static Value convert(Value v, const Type& t) {
    if (t.array || t.base == Type::Struct || t.base == Type::Sampler) return v;
    Value out; out.type = t; out.type.array = 0; 
    for (int i = 0; i < out.count(); ++i) { out.take(i, v, v.count() == 1 ? 0 : i); out.v[i] = whole(out.v[i], t.base); }
    return out;
  }

  // ---- statements
  Flow exec(const Node& n) {
    step();
    switch (n.kind) {
    case Node::Nothing: return Next;
    case Node::Block: { m_scopes.emplace_back(); Flow f = Next; for (const NodePtr& k : n.kids) if ((f = exec(*k)) != Next || discarded) break; m_scopes.pop_back(); return f; }
    case Node::If: {
      const Value c = eval(*n.kids[0]);
      if (!c.known()) { for (size_t i = 1; i < n.kids.size(); ++i) poison(*n.kids[i]); return Next; }
      const bool before = discarded; Flow f = Next;
      if (c.v[0] != 0) f = exec(*n.kids[1]); else if (n.kids.size() > 2) f = exec(*n.kids[2]);
      if (discarded && !before) discardDeps |= c.allDeps();
      if (contains(n, Node::Discard)) discardDeps |= c.allDeps();
      return f;
    }
    case Node::For: case Node::While: case Node::DoWhile: {
      m_scopes.emplace_back(); const bool isFor = n.kind == Node::For; if (isFor) { if (n.kids[0]->kind == Node::Comma || n.kids[0]->kind == Node::Nothing) exec(*n.kids[0]); else eval(*n.kids[0]); }
      const Node& condition = *n.kids[n.kind == Node::While ? 0 : 1]; const Node& body = *n.kids[isFor ? 3 : n.kind == Node::While ? 1 : 0]; Flow f = Next;
      for (bool first = true;; first = false) {
        if (!(first && n.kind == Node::DoWhile)) { const Value c = eval(condition); if (!c.known()) { poison(body); break; } if (c.v[0] == 0) break; }
        f = exec(body); if (discarded || f == Broke || f == Returned) break;
        if (isFor && n.kids[2]->kind != Node::Nothing) eval(*n.kids[2]);
      }
      m_scopes.pop_back(); return f == Returned ? Returned : Next;
    }
    case Node::Switch: {
      const Value v = eval(*n.kids[0]); if (!v.known()) { for (size_t i = 1; i < n.kids.size(); ++i) poison(*n.kids[i]); return Next; }
      size_t from = n.kids.size(); for (int pass = 0; pass < 2 && from == n.kids.size(); ++pass) for (size_t i = 1; i < n.kids.size(); ++i) if (n.kids[i]->kind == Node::Expression && (pass ? n.kids[i]->text == "default" : n.kids[i]->text == "case" && eval(*n.kids[i]->kids[0]).v[0] == v.v[0])) { from = i; break; }
      m_scopes.emplace_back(); Flow f = Next; for (size_t i = from; i < n.kids.size() && f == Next && !discarded; ++i) if (n.kids[i]->kind != Node::Expression) f = exec(*n.kids[i]); m_scopes.pop_back(); return f == Broke ? Next : f;
    }
    case Node::Return: { Value v; if (!n.kids.empty()) v = eval(*n.kids[0]); m_result = std::move(v); return Returned; }
    case Node::Discard: discarded = true; return Returned;
    case Node::Break: return Broke;
    case Node::Continue: return Continued;
    default: eval(n); return Next;
    }
  }
  static bool contains(const Node& n, Node::Kind k) { if (n.kind == k) return true; for (const NodePtr& c : n.kids) if (contains(*c, k)) return true; return false; }
  // Nobody knows whether this runs, so whatever it sets is not known either.
  void poison(const Node& n) {
    if (n.kind == Node::Discard) maybeDiscarded = true;
    if (n.kind == Node::Declare) return;
    if (n.kind == Node::Assign || n.kind == Node::Postfix || (n.kind == Node::Unary && (n.text == "++" || n.text == "--"))) {
      const Node* root = n.kids[0].get(); while (root->kind == Node::Index || root->kind == Node::Member) root = root->kids[0].get();
      if (Value* v = root->kind == Node::Name ? find(root->text) : nullptr) spoil(*v);
    }
    for (const NodePtr& c : n.kids) poison(*c);
  }
  static void spoil(Value& v) { v.lost = 0xffffu; for (Value& p : v.parts) spoil(p); }

  // ---- expressions
  Value eval(const Node& n) {
    step(); std::string path; Type t;
    switch (n.kind) {
    case Node::Number: { Value v; v.type = n.type; v.v[0] = n.number; return v; }
    case Node::Name:
      if (Value* v = find(n.text)) return *v;
      if (uniformPath(n, path, t)) return load(t, path);
      fail("unknown name " + n.text);
    case Node::Index: case Node::Member: {
      if (uniformPath(n, path, t)) return load(t, path);
      const Node& base = *n.kids[0];
      if (n.text == "length" && n.kind == Node::Member) { Value a = eval(base); if (a.type.array) { Value v; builtinType("int", v.type); v.v[0] = double(a.parts.size()); return v; } }
      const Node* root = &base; while (root->kind == Node::Index || root->kind == Node::Member) root = root->kids[0].get();
      if (root->kind == Node::Name && find(root->text)) { Place p = place(n); return read(p); }
      Value whole_ = eval(base); Place p; p.value = &whole_;
      if (n.kind == Node::Index) { const int i = std::max(int(eval(*n.kids[1]).v[0]), 0); if (whole_.type.array) return whole_.parts[std::min(size_t(i), whole_.parts.size() - 1)]; const int rows = whole_.type.rows; if (whole_.type.cols > 1) { p.count = rows; for (int k = 0; k < rows; ++k) p.at[k] = std::min(i, whole_.type.cols - 1) * rows + k; } else { p.count = 1; p.at[0] = std::min(i, rows - 1); } }
      else if (whole_.type.base == Type::Struct) { const auto& list = m_s.structs.at(whole_.type.name); for (size_t i = 0; i < list.size(); ++i) if (list[i].name == n.text) return whole_.parts[i]; fail("no member " + n.text); }
      else p.count = swizzle(n.text, p.at);
      return read(p);
    }
    case Node::Declare: { Value v = n.kids.empty() ? zero(n.type) : eval(*n.kids[0]); if (!n.kids.empty() && !n.type.array) v = convert(v, n.type); m_scopes.back().emplace_back(n.text, v); return v; }
    case Node::Comma: { Value v; for (const NodePtr& k : n.kids) v = eval(*k); return v; }
    case Node::Assign: { Value v = eval(*n.kids[1]); Place p = place(*n.kids[0]); if (n.text != "=") v = binary(n.text.substr(0, n.text.size() - 1), read(p), v); write(p, v); return read(p); }
    case Node::Choose: { const Value c = eval(*n.kids[0]); if (!c.known()) { Value v = eval(*n.kids[1]); spoil(v); return v; } Value v = eval(*n.kids[c.v[0] != 0 ? 1 : 2]); v.mixAll(c.allDeps(), false); return v; }
    case Node::Unary: case Node::Postfix: {
      if (n.text == "++" || n.text == "--") { Place p = place(*n.kids[0]); const Value old = read(p); Value one; one.type = old.type; one.type.rows = one.type.cols = 1; one.v[0] = 1;
        const Value now = binary(n.text == "++" ? "+" : "-", old, one); write(p, now); return n.kind == Node::Postfix ? old : now; }
      Value v = eval(*n.kids[0]); for (int i = 0; i < v.count(); ++i) v.v[i] = n.text == "-" ? whole(-v.v[i], v.type.base) : n.text == "!" ? v.v[i] == 0 : n.text == "~" ? whole(double(~int64_t(v.v[i])), v.type.base) : v.v[i];
      return v;
    }
    case Node::Binary: {
      Value a = eval(*n.kids[0]);
      if (a.known() && ((n.text == "&&" && a.v[0] == 0) || (n.text == "||" && a.v[0] != 0))) { Value v = a; v.v[0] = n.text == "||"; return v; }
      const Value b = eval(*n.kids[1]);
      if (!watched.empty() && n.text == "*" && a.type.cols == 4 && b.count() == 4 && uniformPath(*n.kids[0], path, t) && path == watched) multiplied = b;
      return binary(n.text, a, b);
    }
    case Node::Call: return call(n);
    default: fail("an expression that is a statement");
    }
  }

  static Value binary(const std::string& op, const Value& a, const Value& b) {
    Value r;
    const bool am = a.type.cols > 1, bm = b.type.cols > 1;
    if (op == "*" && (am || bm) && a.count() > 1 && b.count() > 1) {
      // Matrices are kept by column. A vector on the left is a row.
      const int inner = am ? a.type.cols : a.type.rows, rows = am ? a.type.rows : 1, cols = bm ? b.type.cols : 1; r.type.base = Type::Float; r.type.rows = am ? rows : cols; r.type.cols = am && bm ? cols : 1;
      for (int c = 0; c < cols; ++c) for (int y = 0; y < rows; ++y) { double s = 0; const int to = am ? c * rows + y : c; for (int k = 0; k < inner; ++k) { const int x = am ? k * a.type.rows + y : k, z = bm ? c * b.type.rows + k : k; s += a.v[x] * b.v[z]; r.mix(to, a, x); r.mix(to, b, z); } r.v[to] = s; }
      return r;
    }
    const Value& shape = a.count() >= b.count() ? a : b; r.type = shape.type; r.type.array = 0;
    if (a.type.base == Type::Float || b.type.base == Type::Float) r.type.base = Type::Float;
    const bool wholeNumbers = r.type.base != Type::Float; const int n = shape.count();
    if (op == "==" || op == "!=") { bool same = true; for (int i = 0; i < n; ++i) same &= a.v[a.count() == 1 ? 0 : i] == b.v[b.count() == 1 ? 0 : i]; builtinType("bool", r.type); r.v[0] = same == (op == "=="); r.mixAll(a.allDeps() | b.allDeps(), !a.known() || !b.known()); return r; }
    if (op == "<" || op == ">" || op == "<=" || op == ">=" || op == "&&" || op == "||" || op == "^^") {
      const double x = a.v[0], y = b.v[0]; builtinType("bool", r.type); r.mix(0, a, 0); r.mix(0, b, 0); r.v[0] = op == "<" ? x < y : op == ">" ? x > y : op == "<=" ? x <= y : op == ">=" ? x >= y : op == "&&" ? x != 0 && y != 0 : op == "||" ? x != 0 || y != 0 : (x != 0) != (y != 0); return r;
    }
    for (int i = 0; i < n; ++i) {
      const int ai = a.count() == 1 ? 0 : i, bi = b.count() == 1 ? 0 : i; const double x = a.v[ai], y = b.v[bi]; double z; r.mix(i, a, ai); r.mix(i, b, bi);
      if (op == "+") z = x + y; else if (op == "-") z = x - y; else if (op == "*") z = x * y;
      else if (op == "/") z = wholeNumbers ? (y == 0 ? 0 : std::trunc(x / y)) : x / y;
      else { const int64_t p = int64_t(x), q = int64_t(y); z = double(op == "%" ? (q ? p % q : 0) : op == "&" ? p & q : op == "|" ? p | q : op == "^" ? p ^ q : op == "<<" ? int64_t(uint64_t(p) << (q & 31)) : p >> (q & 31)); }
      r.v[i] = whole(z, r.type.base == Type::Bool ? Type::Int : r.type.base);
    }
    return r;
  }

  Value call(const Node& n) {
    std::vector<Value> a; uint64_t deps = 0; bool unknown = false;
    for (const NodePtr& k : n.kids) { a.push_back(eval(*k)); deps |= a.back().allDeps(); unknown |= !a.back().known(); }
    if (n.type.base != Type::Void) return construct(n.type, a);

    // One of the shader's own functions. Its parameters pick between functions of the same name.
    const Function* best = nullptr; auto range = m_s.functions.equal_range(n.text);
    for (auto it = range.first; it != range.second; ++it) {
      const Function& f = it->second; if (f.parameters.size() != a.size()) continue; bool same = true;
      for (size_t i = 0; i < a.size(); ++i) same &= f.parameters[i].type.rows == a[i].type.rows && f.parameters[i].type.cols == a[i].type.cols && f.parameters[i].type.base == a[i].type.base;
      if (same || !best) best = &f;
      if (same) break;
    }
    if (best) {
      if (++m_depth > 32) fail("functions that call themselves");
      std::vector<std::vector<std::pair<std::string, Value>>> outer; outer.swap(m_scopes); m_scopes.emplace_back();
      for (size_t i = 0; i < a.size(); ++i) m_scopes[0].emplace_back(best->parameters[i].name, best->parameters[i].in ? convert(a[i], best->parameters[i].type) : zero(best->parameters[i].type));
      m_result = Value(); exec(*best->body); Value result = m_result; if (best->type.base != Type::Void) result = convert(result, best->type);
      std::vector<std::pair<std::string, Value>> locals = std::move(m_scopes[0]); m_scopes.swap(outer); --m_depth;
      for (size_t i = 0; i < a.size(); ++i) if (best->parameters[i].out) write(place(*n.kids[i]), locals[i].second);
      return result;
    }
    if (!a.empty() && a[0].type.base == Type::Sampler) return fetch(n.text, a);
    // Most of them work number by number. For the others, everything that goes in counts for everything that comes out.
    static const std::set<std::string> across = { "dot", "length", "distance", "normalize", "cross", "reflect", "faceforward", "any", "all", "transpose", "inverse", "refract", "outerProduct", "determinant" };
    Value r = builtin(n.text, n, a);
    if (across.count(n.text) || r.count() == 1) r.mixAll(deps, unknown); else for (int i = 0; i < r.count(); ++i) for (const Value& x : a) r.mix(i, x, x.count() == 1 ? 0 : std::min(i, x.count() - 1));
    return r;
  }

  Value construct(const Type& t, const std::vector<Value>& a) {
    Value r; r.type = t;
    if (t.array) { r.type.array = int(a.size()); r.parts = a; return r; }
    if (t.base == Type::Struct) { r.parts = a; return r; }
    const int n = r.count();
    if (a.size() == 1 && t.cols > 1) {                            // a matrix from a number or from another matrix
      for (int c = 0; c < t.cols; ++c) for (int y = 0; y < t.rows; ++y) { const int to = c * t.rows + y; if (a[0].type.cols > 1 && c < a[0].type.cols && y < a[0].type.rows) r.take(to, a[0], c * a[0].type.rows + y); else if (c == y && a[0].count() == 1) r.take(to, a[0], 0); else r.v[to] = c == y; }
      return r;
    }
    if (a.size() == 1 && a[0].count() == 1) { for (int i = 0; i < n; ++i) { r.take(i, a[0], 0); r.v[i] = whole(r.v[i], t.base); } return r; }
    int k = 0; for (const Value& v : a) for (int i = 0; i < v.count() && k < n; ++i, ++k) { r.take(k, v, i); r.v[k] = whole(r.v[k], t.base); }
    return r;
  }

  Value fetch(const std::string& name, const std::vector<Value>& a) {
    Value r; builtinType("vec4", r.type);
    if (name == "textureSize") { r.type.base = Type::Int; r.type.rows = 2; r.v[0] = r.v[1] = 256; return r; }
    if (a.size() < 2) fail(name);
    std::string s = a[0].sampler.substr(0, a[0].sampler.find('[')); Fetch f{ s, a[1] };
    if (name.find("Proj") != std::string::npos && a[1].count() > 2) { const double w = a[1].v[a[1].count() - 1]; for (double& x : f.uv.v) x = w != 0 ? x / w : 0; }
    if (name == "texelFetch") spoil(f.uv);                // whole texels, not 0 to 1
    fetches.push_back(f);
    std::array<double, 4> c = { 0.5, 0.5, 0.5, 1 }; if (textures) { auto it = textures->color.find(s); if (it != textures->color.end()) c = it->second; }
    for (int i = 0; i < 4; ++i) r.v[i] = c[size_t(i)];
    return r;
  }

  static Value builtin(const std::string& name, const Node& n, std::vector<Value>& a) {
    using F1 = double (*)(double); using F2 = double (*)(double, double); using F3 = double (*)(double, double, double);
    static const std::unordered_map<std::string, F1> one = {
      { "radians", [](double x) { return x * 0.017453292519943295; } }, { "degrees", [](double x) { return x * 57.29577951308232; } }, { "sin", [](double x) { return std::sin(x); } }, { "cos", [](double x) { return std::cos(x); } }, { "tan", [](double x) { return std::tan(x); } },
      { "asin", [](double x) { return std::asin(x); } }, { "acos", [](double x) { return std::acos(x); } }, { "sinh", [](double x) { return std::sinh(x); } }, { "cosh", [](double x) { return std::cosh(x); } }, { "tanh", [](double x) { return std::tanh(x); } },
      { "exp", [](double x) { return std::exp(x); } }, { "log", [](double x) { return std::log(x); } }, { "exp2", [](double x) { return std::exp2(x); } }, { "log2", [](double x) { return std::log2(x); } }, { "sqrt", [](double x) { return std::sqrt(x); } }, { "inversesqrt", [](double x) { return 1 / std::sqrt(x); } },
      { "abs", [](double x) { return std::fabs(x); } }, { "sign", [](double x) { return x > 0 ? 1.0 : x < 0 ? -1.0 : 0.0; } }, { "floor", [](double x) { return std::floor(x); } }, { "ceil", [](double x) { return std::ceil(x); } }, { "trunc", [](double x) { return std::trunc(x); } }, { "round", [](double x) { return std::round(x); } },
      { "roundEven", [](double x) { return std::nearbyint(x); } }, { "fract", [](double x) { return x - std::floor(x); } }, { "saturate", [](double x) { return std::min(std::max(x, 0.0), 1.0); } }, { "dFdx", [](double) { return 0.0; } }, { "dFdy", [](double) { return 0.0; } }, { "fwidth", [](double) { return 0.0; } } };
    static const std::unordered_map<std::string, F2> two = {
      { "pow", [](double x, double y) { return std::pow(x, y); } }, { "mod", [](double x, double y) { return y != 0 ? x - y * std::floor(x / y) : 0; } }, { "min", [](double x, double y) { return std::min(x, y); } }, { "max", [](double x, double y) { return std::max(x, y); } }, { "step", [](double e, double x) { return x < e ? 0.0 : 1.0; } }, { "atan", [](double y, double x) { return std::atan2(y, x); } } };
    static const std::unordered_map<std::string, F3> three = {
      { "clamp", [](double x, double lo, double hi) { return std::min(std::max(x, lo), hi); } }, { "mix", [](double x, double y, double k) { return x * (1 - k) + y * k; } }, { "fma", [](double x, double y, double z) { return x * y + z; } },
      { "smoothstep", [](double e0, double e1, double x) { const double t = e1 != e0 ? std::min(std::max((x - e0) / (e1 - e0), 0.0), 1.0) : (x < e0 ? 0.0 : 1.0); return t * t * (3 - 2 * t); } } };
    static const std::unordered_map<std::string, F2> compare = {
      { "lessThan", [](double x, double y) { return double(x < y); } }, { "lessThanEqual", [](double x, double y) { return double(x <= y); } }, { "greaterThan", [](double x, double y) { return double(x > y); } }, { "greaterThanEqual", [](double x, double y) { return double(x >= y); } }, { "equal", [](double x, double y) { return double(x == y); } }, { "notEqual", [](double x, double y) { return double(x != y); } } };
    Value r; if (a.empty()) { spoil(r); builtinType("float", r.type); return r; }
    size_t widest = 0; for (size_t i = 1; i < a.size(); ++i) if (a[i].count() > a[widest].count()) widest = i;
    r.type = a[widest].type; const int c = r.count(); auto at = [&](size_t i, int k) { return a[i].v[a[i].count() == 1 ? 0 : k]; };
    if (a.size() == 1) { if (name == "atan") { for (int i = 0; i < c; ++i) r.v[i] = std::atan(a[0].v[i]); return r; } auto f = one.find(name); if (f != one.end()) { for (int i = 0; i < c; ++i) r.v[i] = f->second(a[0].v[i]); return r; } }
    if (a.size() == 2) {
      auto f = two.find(name); if (f != two.end()) { for (int i = 0; i < c; ++i) r.v[i] = f->second(at(0, i), at(1, i)); return r; }
      f = compare.find(name); if (f != compare.end()) { r.type.base = Type::Bool; for (int i = 0; i < c; ++i) r.v[i] = f->second(at(0, i), at(1, i)); return r; }
    }
    if (a.size() == 3) {
      if (name == "mix" && a[2].type.base == Type::Bool) { for (int i = 0; i < c; ++i) r.v[i] = at(2, i) != 0 ? at(1, i) : at(0, i); r.type = a[0].type; return r; }
      auto f = three.find(name); if (f != three.end()) { for (int i = 0; i < c; ++i) r.v[i] = f->second(at(0, i), at(1, i), at(2, i)); return r; }
    }
    auto dot = [](const Value& x, const Value& y) { double s = 0; for (int i = 0; i < x.count(); ++i) s += x.v[i] * y.v[i]; return s; };
    auto number = [&](double x) { builtinType("float", r.type); r.v[0] = x; return r; };
    if (name == "dot" && a.size() == 2) return number(dot(a[0], a[1]));
    if (name == "length") return number(std::sqrt(dot(a[0], a[0])));
    if (name == "distance" && a.size() == 2) { const Value d = binary("-", a[0], a[1]); return number(std::sqrt(dot(d, d))); }
    if (name == "normalize") { const double l = std::sqrt(dot(a[0], a[0])); for (int i = 0; i < c; ++i) r.v[i] = l > 0 ? a[0].v[i] / l : 0; return r; }
    if (name == "cross" && a.size() == 2) { for (int i = 0; i < 3; ++i) r.v[i] = a[0].v[(i + 1) % 3] * a[1].v[(i + 2) % 3] - a[0].v[(i + 2) % 3] * a[1].v[(i + 1) % 3]; return r; }
    if (name == "reflect" && a.size() == 2) { const double k = 2 * dot(a[1], a[0]); for (int i = 0; i < c; ++i) r.v[i] = a[0].v[i] - k * a[1].v[i]; return r; }
    if (name == "faceforward" && a.size() == 3) { const double s = dot(a[2], a[1]) < 0 ? 1 : -1; for (int i = 0; i < c; ++i) r.v[i] = s * a[0].v[i]; return r; }
    if (name == "not") { for (int i = 0; i < c; ++i) r.v[i] = a[0].v[i] == 0; return r; }
    if (name == "any" || name == "all") { bool any = false, all = true; for (int i = 0; i < c; ++i) { any |= a[0].v[i] != 0; all &= a[0].v[i] != 0; } builtinType("bool", r.type); r.v[0] = name == "any" ? any : all; return r; }
    if (name == "transpose") { r.type.rows = a[0].type.cols; r.type.cols = a[0].type.rows; for (int x = 0; x < r.type.cols; ++x) for (int y = 0; y < r.type.rows; ++y) r.v[x * r.type.rows + y] = a[0].v[y * a[0].type.rows + x]; return r; }
    if (name == "matrixCompMult" && a.size() == 2) { for (int i = 0; i < c; ++i) r.v[i] = a[0].v[i] * a[1].v[i]; return r; }
    if (name == "floatBitsToInt" || name == "floatBitsToUint") { r.type.base = name == "floatBitsToInt" ? Type::Int : Type::Uint; for (int i = 0; i < c; ++i) { const float f = float(a[0].v[i]); uint32_t u; std::memcpy(&u, &f, 4); r.v[i] = whole(double(u), r.type.base); } return r; }
    if (name == "intBitsToFloat" || name == "uintBitsToFloat") { r.type.base = Type::Float; for (int i = 0; i < c; ++i) { const uint32_t u = uint32_t(int64_t(a[0].v[i])); float f; std::memcpy(&f, &u, 4); r.v[i] = f; } return r; }
    if (name == "inverse" || name == "refract" || name == "outerProduct" || name == "determinant" || name.compare(0, 6, "unpack") == 0 || name.compare(0, 4, "pack") == 0) {
      static const std::unordered_map<std::string, const char*> types = { { "determinant", "float" }, { "unpackHalf2x16", "vec2" }, { "unpackUnorm2x16", "vec2" }, { "unpackSnorm2x16", "vec2" }, { "unpackUnorm4x8", "vec4" }, { "unpackSnorm4x8", "vec4" } };
      auto t = types.find(name); if (t != types.end()) builtinType(t->second, r.type); else if (name == "outerProduct") { r.type.rows = a[0].type.rows; r.type.cols = a[1].type.rows; } else if (name.compare(0, 4, "pack") == 0) builtinType("uint", r.type);
      spoil(r); return r;
    }
    fail("unknown function " + n.text);
  }
};

} // namespace

// ---------------------------------------------------------------- the questions

struct ShaderReader::Impl {
  Shader vertex, fragment;

  // As a component, a dim gray, and the same with its alpha changed. Bright colors can run into the shader's upper limit.
  static constexpr int kDim = 16;

  // Everything that one run of both shaders tells.
  struct Run { Value color; std::vector<Fetch> fetches; bool discarded = false, maybe = false; uint64_t discardDeps = 0; };

  Run run(const Uniforms& uniforms, std::vector<std::string>& names, const std::string& attribute, int component, double amount, const Sampled* textures, bool far = false) const {
    Machine v(vertex, uniforms, names);
    for (const Global& g : vertex.globals) if (g.role == Global::In) {
      Value a = v.zero(g.type); std::string s; for (char c : g.name) s += char(std::tolower(static_cast<unsigned char>(c)));
      const bool position = s.find("pos") != std::string::npos || s.find("vertex") != std::string::npos, color = s.find("color") != std::string::npos || s.find("colour") != std::string::npos, normal = s.find("normal") != std::string::npos;
      if (g.type.base == Type::Float && !g.type.array) { if (color) for (double& x : a.v) x = 1; else if (normal) { a.v[1] = 0.8; a.v[2] = 0.6; } else if (position) { a.v[0] = 0.31; a.v[1] = 0.23; a.v[2] = 0.17; if (far) { a.v[0] = 1e7; a.v[1] = -3.6e6; } } if (g.type.rows == 4 && !color) a.v[3] = position ? 1 : 0; }
      if (g.name == attribute && component >= kDim) { a.v[0] = a.v[1] = a.v[2] = 0.3; a.v[3] += component > kDim ? amount : 0; } else if (g.name == attribute) a.v[component] += amount;
      v.globals[g.name] = a;
    }
    v.run();
    Machine f(fragment, uniforms, names); f.textures = textures;
    for (const Global& g : fragment.globals) if (g.role == Global::In || g.role == Global::Out) { auto it = v.globals.find(g.name); auto own = vertex.byName.find(g.name); if (it != v.globals.end() && own != vertex.byName.end() && vertex.globals[own->second].role == Global::Out) f.globals[g.name] = it->second; }
    f.run();
    Run r; r.fetches = std::move(f.fetches); r.discarded = f.discarded; r.maybe = f.maybeDiscarded; r.discardDeps = f.discardDeps;
    // The first color output: gl_FragColor, gl_FragData[0], or the first out variable of the shader.
    const Value* out = nullptr;
    for (const Global& g : fragment.globals) if (g.role == Global::Out && !vertex.byName.count(g.name) && g.type.base == Type::Float && g.type.rows >= 3) { out = &f.globals.at(g.name); break; }
    if (!out) { const Value& data = f.globals.at("gl_FragData").parts[0]; bool used = false; for (double x : data.v) used |= x != 0; out = used ? &data : &f.globals.at("gl_FragColor"); }
    r.color = out->type.array ? out->parts[0] : *out;
    return r;
  }
};

ShaderReader::ShaderReader() : m(std::make_unique<Impl>()) {}
ShaderReader::~ShaderReader() = default;

std::shared_ptr<ShaderReader> ShaderReader::open(const std::string& vertex, const std::string& fragment, std::string* problem, bool clipDistances) {
  if (vertex.empty() || fragment.empty()) { if (problem) *problem = "the game did not hand over its source"; return nullptr; }
  try {
    std::shared_ptr<ShaderReader> r(new ShaderReader()); r->m->vertex.clipDistances = r->m->fragment.clipDistances = clipDistances;
    Parser(Preprocessor().run(vertex), r->m->vertex).run(); Parser(Preprocessor().run(fragment), r->m->fragment).run();
    return r;
  } catch (const std::exception& e) { if (problem) *problem = e.what(); return nullptr; }
}

int ShaderReader::element(const Uniforms& uniforms, const std::string& attribute, double value, const std::string& matrices) const {
  std::vector<std::string> names; Machine v(m->vertex, uniforms, names);
  for (const Global& g : m->vertex.globals) if (g.role == Global::In) { Value a = v.zero(g.type); if (g.name == attribute) a.v[0] = value; v.globals[g.name] = a; }
  v.run(); int found = -1;
  for (const std::string& n : names) if (n.size() > matrices.size() + 1 && !n.compare(0, matrices.size(), matrices) && n[matrices.size()] == '[') { if (found >= 0) return -1; found = std::atoi(n.c_str() + matrices.size() + 1); }
  return found;
}

bool ShaderReader::moved(const Uniforms& uniforms, const std::string& position, const std::string& matrix, double by[3], std::vector<std::string>& names) const {
  // The last vertex is off the axes, where anything that is not a plain move shows.
  static constexpr double kAt[3][3] = { { 0, 0, 0 }, { 1, 2, 3 }, { -40, 7, 25 } };
  for (int i = 0; i < 3; ++i) {
    Machine v(m->vertex, uniforms, names); v.watched = matrix; bool found = false;
    for (const Global& g : m->vertex.globals) if (g.role == Global::In) {
      Value a = v.zero(g.type); if (g.name == position) { found = true; for (int k = 0; k < 3; ++k) a.v[k] = kAt[i][k]; a.v[3] = 1; }
      v.globals[g.name] = a;
    }
    if (!found) return false;
    v.run(); const Value& p = v.multiplied;
    if (p.count() != 4 || !p.known() || std::fabs(p.v[3] - 1) > 1e-6) return false;
    for (int k = 0; k < 3; ++k) { const double d = p.v[k] - kAt[i][k]; if (!i) by[k] = d; else if (!(std::fabs(d - by[k]) < 1e-4)) return false; }
  }
  return true;
}

bool ShaderReader::tints(const Uniforms& uniforms, const std::string& name, const std::string& sampler, bool& alpha) const {
  std::vector<std::string> names; Sampled lit; lit.color[sampler] = { 0.5, 0.5, 0.5, 1 }; Value seen[5];
  for (int c = 0; c < 5; ++c) {
    const Uniforms own = [&](const std::string& n, float* out, int count) {
      if (n != name) return uniforms(n, out, count);
      for (int k = 0; k < count; ++k) out[k] = k == c ? 0.3f : 0.6f;
      return true;
    };
    seen[c] = m->run(own, names, "", 0, 0, &lit).color;                         // the last one has nothing changed
  }
  const Value& all = seen[4]; if (all.count() < 3 || all.lost & 7u) return false;
  for (int c = 0; c < 3; ++c) for (int k = 0; k < 3; ++k) {
    if (seen[c].lost >> k & 1 || std::fabs(all.v[k]) < 1e-4 || std::fabs(seen[c].v[k] / all.v[k] - (k == c ? 0.5 : 1)) > 0.02) return false;
  }
  alpha = all.count() > 3 && !((all.lost | seen[3].lost) >> 3 & 1) && std::fabs(all.v[3]) > 1e-4 && std::fabs(seen[3].v[3] / all.v[3] - 0.5) < 0.02;
  return true;
}

bool ShaderReader::clip(const Uniforms& uniforms, const std::string& position, double out[16], bool& depth, std::vector<std::string>& names) const {
  depth = true; static constexpr double kAt[5][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 3, -2, 5 } }; double seen[5][4];
  for (int i = 0; i < 5; ++i) {
    Machine v(m->vertex, uniforms, names); bool found = false;
    for (const Global& g : m->vertex.globals) if (g.role == Global::In) {
      Value a = v.zero(g.type); if (g.name == position) { found = true; for (int k = 0; k < std::min(g.type.rows, 3); ++k) a.v[k] = kAt[i][k]; if (g.type.rows == 4) a.v[3] = 1; }
      v.globals[g.name] = a;
    }
    if (!found) return false;
    v.run(); const auto p = v.globals.find("gl_Position");
    if (p == v.globals.end() || p->second.count() != 4 || (p->second.lost & 11u)) return false;
    depth &= !(p->second.lost & 4u) && std::isfinite(p->second.v[2]);
    for (int k = 0; k < 4; ++k) seen[i][k] = k == 2 && !depth ? 0 : p->second.v[k];
  }
  double size = 1e-6; for (auto& row : seen) for (double x : row) { if (!std::isfinite(x)) return false; size = std::max(size, std::fabs(x)); }
  for (int k = 0; k < 4; ++k) {
    double sum = seen[0][k]; for (int i = 0; i < 3; ++i) { out[i * 4 + k] = seen[i + 1][k] - seen[0][k]; sum += out[i * 4 + k] * kAt[4][i]; } out[12 + k] = seen[0][k];
    if (std::fabs(sum - seen[4][k]) > 1e-5 * size) { if (k != 2) return false; depth = false; }                // bent by wind, or skinned
  }
  return true;
}

ShaderFacts ShaderReader::read(const Uniforms& uniforms, const std::string& preferred, const std::string& color, const std::function<int(const std::string&)>& nameScore) const {
  ShaderFacts out; std::vector<std::string> names; uint64_t deps = 0;
  const Impl::Run base = m->run(uniforms, names, "", 0, 0, nullptr);

  // A color texture is one whose red shows up in the picture's red, and not in its green. Lights and normals reach every channel.
  std::vector<std::string> samplers; for (const Fetch& f : base.fetches) if (std::find(samplers.begin(), samplers.end(), f.sampler) == samplers.end()) samplers.push_back(f.sampler);
  int best = -1000000;
  for (const std::string& s : samplers) {
    double own[3] = {}, other = 0; bool known = true;
    for (int c = 0; c < 3 && known; ++c) {
      Sampled t[2]; for (int k = 0; k < 2; ++k) { std::array<double, 4> x = { 0.5, 0.5, 0.5, 1 }; x[size_t(c)] = k ? 0.8 : 0.3; t[k].color[s] = x; }
      const Impl::Run a = m->run(uniforms, names, "", 0, 0, &t[0]), b = m->run(uniforms, names, "", 0, 0, &t[1]);
      known = !((a.color.lost | b.color.lost) & 7u); for (int k = 0; k < 3; ++k) { const double d = std::fabs(b.color.v[k] - a.color.v[k]); if (k == c) own[c] = d; else other = std::max(other, d); }
    }
    const double least = std::min(own[0], std::min(own[1], own[2]));
    // Without light at the moment of asking, everything is black. The names decide then.
    const int color = !known || std::max(other, std::max(own[0], std::max(own[1], own[2]))) < 1e-6 ? 0 : least > 1e-6 && other < least * 0.5 ? 1 : -1;
    const int score = color * 1000 + (s == preferred ? 500 : 0) + nameScore(s);
    if (score > best) { best = score; out.sampler = s; }
  }
  out.sampled = !samplers.empty() && best > -1000;
  if (!out.sampled) return out;

  auto uvOf = [&](const Impl::Run& r) -> const Value* { for (const Fetch& f : r.fetches) if (f.sampler == out.sampler) return f.uv.count() >= 2 && !(f.uv.lost & 3u) ? &f.uv : nullptr; return nullptr; };
  const Value* origin = uvOf(base);
  if (origin) {
    deps |= origin->deps[0] | origin->deps[1];
    // Which numbers of which attribute move the coordinates, and how far.
    struct Move { const Global* g; int component; double d[2]; }; std::vector<Move> moves; bool other = false;
    for (const Global& g : m->vertex.globals) {
      if (g.role != Global::In || g.type.base != Type::Float || g.type.cols > 1 || g.type.array) continue;
      for (int c = 0; c < g.type.rows; ++c) {
        const Impl::Run r = m->run(uniforms, names, g.name, c, 1, nullptr); const Value* uv = uvOf(r); if (!uv) { other = true; continue; }
        Move move{ &g, c, { uv->v[0] - origin->v[0], uv->v[1] - origin->v[1] } }; if (std::fabs(move.d[0]) + std::fabs(move.d[1]) > 1e-9) moves.push_back(move);
      }
    }
    // One number for one of the two coordinates. The other coordinate is the same everywhere, such as the time of day in a picture of the sky.
    if (!other && moves.size() == 1) moves.insert(std::fabs(moves[0].d[0]) < std::fabs(moves[0].d[1]) ? moves.begin() : moves.end(), Move{ moves[0].g, moves[0].component, { 0, 0 } });
    if (!other && moves.size() == 2 && moves[0].g == moves[1].g) {
      const Move& far = moves[0].d[0] == 0 && moves[0].d[1] == 0 ? moves[1] : moves[0];
      const Impl::Run two = m->run(uniforms, names, far.g->name, far.component, 2, nullptr); const Value* uv = uvOf(two);   // twice as far, or it is no plain mapping
      if (uv && std::fabs(uv->v[0] - origin->v[0] - 2 * far.d[0]) + std::fabs(uv->v[1] - origin->v[1] - 2 * far.d[1]) < 1e-4 * (1 + std::fabs(far.d[0]) + std::fabs(far.d[1]))) {
        out.mapped = true; out.attribute = moves[0].g->name; out.component[0] = moves[0].component; out.component[1] = moves[1].component;
        const double m6[6] = { moves[0].d[0], moves[1].d[0], origin->v[0], moves[0].d[1], moves[1].d[1], origin->v[1] }; for (int i = 0; i < 6; ++i) out.uv[i] = float(m6[i]);
      }
    }
  }

  // The alpha at which the shader stops throwing pixels away.
  if (!m->fragment.discards) out.cutoutKnown = true;
  else {
    bool sure = true; auto dropped = [&](double alpha) { Sampled t; t.color[out.sampler] = { 0.5, 0.5, 0.5, alpha }; const Impl::Run r = m->run(uniforms, names, "", 0, 0, &t); deps |= r.discardDeps; sure &= !r.maybe; return r.discarded; };
    const bool none = dropped(0), full = dropped(1);
    out.cutoutKnown = sure; out.cutout = none && !full;
    if (out.cutout) { double lo = 0, hi = 1; for (int i = 0; i < 9; ++i) { const double mid = (lo + hi) / 2; (dropped(mid) ? lo : hi) = mid; } out.alphaRef = float((lo + hi) / 2); }
    // Some games mark what is not there with a color.
    else if (sure && !none && !full) for (const std::array<double, 4>& key : { std::array<double, 4>{ 1, 0, 1, 1 }, { 0, 1, 0, 1 }, { 0, 0, 0, 1 } }) {
      Sampled t; t.color[out.sampler] = key; const Impl::Run r = m->run(uniforms, names, "", 0, 0, &t);
      if (r.discarded && !r.maybe) { out.keyed = out.cutout = true; for (int i = 0; i < 3; ++i) out.key[i] = uint8_t(key[size_t(i)] * 255); break; }
    }
  }
  // Vertex colors carry light, wind or anything else as often as color, and their alpha is seldom opacity.
  if (!color.empty()) {
    auto differs = [](const Value& a, const Value& b, int from, int to) { for (int i = from; i < to; ++i) if ((a.lost | b.lost) >> i & 1 || std::fabs(a.v[i] - b.v[i]) > 1e-6) return true; return false; };
    Sampled lit; lit.color[out.sampler] = { 0.5, 0.5, 0.5, 1 }; const Impl::Run full = m->run(uniforms, names, "", 0, 0, &lit);
    // Fog or darkness can hide the surface at the moment of asking. When not even the texture shows, there is nothing to learn.
    Sampled other; other.color[out.sampler] = { 0.3, 0.8, 0.6, 1 }; out.visible = differs(full.color, m->run(uniforms, names, "", 0, 0, &other).color, 0, 3); bool tints = !out.visible;
    for (int c = 0; c < 3; ++c) { const Impl::Run less = m->run(uniforms, names, color, c, -0.9, &lit); tints |= differs(full.color, less.color, 0, 3); }
    const Impl::Run faint = m->run(uniforms, names, color, 3, -0.9, &lit);
    out.bakedLight = tints && !differs(full.color, faint.color, 3, 4) && !faint.discarded
      && differs(m->run(uniforms, names, color, Impl::kDim, 0, &lit).color, m->run(uniforms, names, color, Impl::kDim + 1, -0.9, &lit).color, 0, 3);
    // The opacity can depend on the angle of view. A vertex very far away has the same angle wherever the camera is, and most surfaces are seen flat.
    if (const Impl::Run none = m->run(uniforms, names, color, 3, -1, &lit, true), all = m->run(uniforms, names, color, 3, 0, &lit, true); !((none.color.lost | all.color.lost) >> 3 & 1) && std::isfinite(none.color.v[3]) && std::isfinite(all.color.v[3])) {
      out.opacity[0] = float(std::min(std::max(none.color.v[3], 0.0), 1.0)); out.opacity[1] = float(std::min(std::max(all.color.v[3], 0.0), 1.0));
    }
    out.vertexColor = tints; out.vertexAlpha = differs(full.color, faint.color, 3, 4) || faint.discarded != full.discarded || faint.maybe;
  }
  for (size_t i = 0; i < names.size(); ++i) if (deps & (1ull << std::min<size_t>(i, 63))) out.uniforms.push_back(names[i]);
  return out;
}

} // namespace rpm
