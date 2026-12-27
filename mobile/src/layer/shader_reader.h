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
  bool keyed = false; uint8_t key[3] = {};   // this color of the texture is cut away
  bool vertexColor = true, vertexAlpha = true;   // the vertex color tints the picture, and its alpha is opacity. Games also keep other things there.
  bool bakedLight = false;               // the vertex alpha makes the picture brighter or darker, so the color holds light and not paint
  float opacity[2] = { 0, 1 };           // what the surface has when the vertex alpha is 0 and 1. Some shaders keep another meaning in that alpha.
  bool visible = true;                   // false: fog or darkness hid the texture, so what is said about the vertex color is a guess
  std::vector<std::string> uniforms;     // what the answer depends on. It has to be asked again when one of them changes.
};

class ShaderReader {
public:
  // Copies up to count floats of a uniform, named as glGetActiveUniform names it. Returns false when there is no value.
  using Uniforms = std::function<bool(const std::string& name, float* out, int count)>;

  // clipDistances: also read shaders that write gl_ClipDistance and gl_CullDistance.
  static std::shared_ptr<ShaderReader> open(const std::string& vertex, const std::string& fragment, std::string* problem = nullptr, bool clipDistances = false);
  ~ShaderReader();

  // preferred: the sampler that its name speaks for, kept unless the shader shows that it is not a color. nameScore ranks the others.
  // color: the attribute that holds the vertex color, or empty.
  ShaderFacts read(const Uniforms& uniforms, const std::string& preferred, const std::string& color, const std::function<int(const std::string&)>& nameScore) const;

  // How far the vertex shader moves the position attribute before it multiplies it with the uniform matrix. Returns false when it does
  // anything else with it. uniforms: what the answer depends on.
  bool moved(const Uniforms& uniforms, const std::string& position, const std::string& matrix, double by[3], std::vector<std::string>& names) const;

  // The matrix that takes the position attribute to gl_Position, column by column, whatever the shader calls the parts of it. Returns false
  // when there is no such matrix, as with a skinned mesh. depth: whether the depth follows from it
  // too. Some shaders round the depth, and then only the place on the screen does. names: what the answer depends on.
  bool clip(const Uniforms& uniforms, const std::string& position, double out[16], bool& depth, std::vector<std::string>& names) const;

  // Whether the color of the picture is multiplied with this uniform, channel by channel, as with the color of a material. alpha: also the opacity.
  bool tints(const Uniforms& uniforms, const std::string& name, const std::string& sampler, bool& alpha) const;

  // Which element of an array of matrices the vertex shader takes when the attribute has this value, or -1 when that is not clear.
  int element(const Uniforms& uniforms, const std::string& attribute, double value, const std::string& matrices) const;

private:
  ShaderReader();
  struct Impl; std::unique_ptr<Impl> m;
};

} // namespace rpm
