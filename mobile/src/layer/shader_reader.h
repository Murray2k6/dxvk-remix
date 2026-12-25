// Reads a game's own GLSL. It runs the vertex and the fragment shader on the CPU with the values that the game has set, and finds out
// which texture gives the surface its color, how its coordinates come out of the vertices, and which alpha cuts a pixel away.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rpm {

struct ShaderFacts {
  bool sampled = false;                  // a texture that gives the color was found
  std::string sampler;                   // its uniform, without an array index
  bool mapped = false;                   // its coordinates are attribute * uv, as below
  std::string attribute; int component[2] = { 0, 1 };
  float uv[6] = { 1, 0, 0, 0, 1, 0 };    // u = uv[0] * s + uv[1] * t + uv[2], and v from the other three
  bool cutoutKnown = false, cutout = false;
  float alphaRef = 0.5f;                 // alpha below this is cut away
  std::vector<std::string> uniforms;     // what the answer depends on. It has to be asked again when one of them changes.
};

class ShaderReader {
public:
  // Copies up to count floats of a uniform, named as glGetActiveUniform names it. Returns false when there is no value.
  using Uniforms = std::function<bool(const std::string& name, float* out, int count)>;

  static std::shared_ptr<ShaderReader> open(const std::string& vertex, const std::string& fragment, std::string* problem = nullptr);
  ~ShaderReader();

  // preferred: the sampler that its name speaks for, kept unless the shader shows that it is not a color. nameScore ranks the others.
  ShaderFacts read(const Uniforms& uniforms, const std::string& preferred, const std::function<int(const std::string&)>& nameScore) const;

private:
  ShaderReader();
  struct Impl; std::unique_ptr<Impl> m;
};

} // namespace rpm
