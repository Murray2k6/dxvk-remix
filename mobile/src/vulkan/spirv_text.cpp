#include "spirv_text.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "spirv_glsl.hpp"

namespace rpm {
namespace {

using namespace spirv_cross;

// Compilers for release builds leave names out, and SPIRV-Cross then calls things _12.
bool isNamed(const std::string& name) { return !name.empty() && name[0] != '_'; }

std::string clean(std::string name) {
  for (char& c : name) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') {
      c = '_';
    }
  }
  return name;
}

uint32_t slotOf(std::map<std::pair<uint32_t, uint32_t>, uint32_t>& slots, uint32_t& next, uint32_t set, uint32_t binding, uint32_t count) {
  const auto [it, fresh] = slots.try_emplace({ set, binding }, next);
  if (fresh) {
    next += count;
  }
  return it->second;
}

} // namespace

ShaderText shaderText(const ShaderInput& input, ShaderSlots& slots) try {
  ShaderText out;
  CompilerGLSL c(input.words, input.count);
  c.set_entry_point(input.entry, input.fragment ? spv::ExecutionModelFragment : spv::ExecutionModelVertex);
  for (const SpecializationConstant& s : c.get_specialization_constants()) {
    if (const auto value = input.constants.find(s.constant_id); value != input.constants.end() && value->second.size() >= 4) {
      uint32_t word;
      std::memcpy(&word, value->second.data(), 4);
      c.get_constant(s.id).m.c[0].r[0].u32 = word;
    }
    c.unset_decoration(s.id, spv::DecorationSpecId);
  }
  CompilerGLSL::Options o;
  o.version = 310; o.es = true; o.emit_push_constant_as_uniform_buffer = true; o.enable_420pack_extension = false;
  o.fragment.default_float_precision = o.fragment.default_int_precision = CompilerGLSL::Options::Highp;
  c.set_common_options(o);

  const auto active = c.get_active_interface_variables(); c.set_enabled_interface_variables(active);
  c.build_combined_image_samplers();
  const ShaderResources r = c.get_shader_resources(active);
  const std::string stage = input.fragment ? "F" : "V";
  // The names of what one stage hands to the other have to match, and only the location says what belongs together.
  for (const Resource& v : input.fragment ? r.stage_inputs : r.stage_outputs) {
    c.set_name(v.id, "between_" + std::to_string(c.get_decoration(v.id, spv::DecorationLocation)) + (c.has_decoration(v.id, spv::DecorationComponent) ? "_" + std::to_string(c.get_decoration(v.id, spv::DecorationComponent)) : ""));
  }
  if (!input.fragment) {
    for (const Resource& v : r.stage_inputs) {
      const uint32_t location = c.get_decoration(v.id, spv::DecorationLocation);
      const auto known = input.attributes.find(location); std::string name = c.get_name(v.id);
      // HLSL compilers write in.var.POSITION, and others in_POSITION0.
      if (!isNamed(name) && known != input.attributes.end()) {
        c.set_name(v.id, known->second);
      } else if (isNamed(name)) {
        c.set_name(v.id, clean(name));
      }
    }
  }
  // A second color for blending needs an extension that phones rarely have for OpenGL ES. Only the first color matters here.
  if (input.fragment) {
    for (const Resource& v : r.stage_outputs) {
      if (c.has_decoration(v.id, spv::DecorationIndex)) {
        const bool second = c.get_decoration(v.id, spv::DecorationIndex) != 0;
        c.unset_decoration(v.id, spv::DecorationIndex);
        if (second) {
          c.set_decoration(v.id, spv::DecorationLocation, 1);
        }
      }
    }
  }
  auto block = [&](const Resource& b, const std::string& fallback) {
    const std::string name = c.get_name(b.base_type_id);
    c.set_name(b.base_type_id, stage + "_" + (isNamed(name) ? clean(name) : fallback));
  };
  for (const Resource& b : r.uniform_buffers) {
    const uint32_t set = c.get_decoration(b.id, spv::DecorationDescriptorSet), binding = c.get_decoration(b.id, spv::DecorationBinding);
    if (!c.get_type(b.type_id).array.empty()) {
      throw CompilerError("an array of uniform buffers");
    }
    const uint32_t slot = slotOf(slots.buffers, slots.nextBuffer, set, binding, 1);
    c.set_decoration(b.id, spv::DecorationBinding, slot);
    block(b, "buffer_" + std::to_string(set) + "_" + std::to_string(binding));
    out.buffers.push_back({ set, binding, slot, false });
  }
  if (!r.push_constant_buffers.empty()) {
    const Resource& b = r.push_constant_buffers[0];
    if (slots.push < 0) {
      slots.push = int(slots.nextBuffer++);
    }
    out.pushSlot = slots.push; out.pushSize = uint32_t(c.get_declared_struct_size(c.get_type(b.base_type_id)));
    c.set_decoration(b.id, spv::DecorationBinding, uint32_t(slots.push));
    block(b, "push");
  }
  auto texture = [&](uint32_t id, uint32_t image, uint32_t sampler) {
    const uint32_t set = c.get_decoration(image, spv::DecorationDescriptorSet), binding = c.get_decoration(image, spv::DecorationBinding);
    const SPIRType& type = c.get_type_from_variable(id); uint32_t count = 1;
    for (uint32_t n : type.array) {
      count *= std::max(n, 1u);
    }
    const uint32_t slot = slotOf(slots.textures, slots.nextTexture, set, binding, count);
    c.set_decoration(id, spv::DecorationBinding, slot);
    const std::string name = c.get_name(image);
    c.set_name(id, isNamed(name) ? clean(name) : "texture_" + std::to_string(set) + "_" + std::to_string(binding));
    out.textures.push_back({ set, binding, slot, type.image.arrayed, sampler ? c.get_decoration(sampler, spv::DecorationDescriptorSet) : ~0u, sampler ? c.get_decoration(sampler, spv::DecorationBinding) : 0 });
  };
  for (const Resource& t : r.sampled_images) {
    texture(t.id, t.id, 0);
  }
  for (const CombinedImageSampler& t : c.get_combined_image_samplers()) {
    texture(t.combined_id, t.image_id, t.sampler_id);
  }
  out.text = c.compile();
  return out;
} catch (const std::exception& e) {
  ShaderText out; out.problem = e.what();
  return out;
}

} // namespace rpm
