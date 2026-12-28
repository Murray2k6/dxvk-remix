// The functions that a game gets instead of the driver's. Included by vulkan_game.cpp, inside its anonymous namespace.

#define RPM_VK(type, name, ...) VKAPI_ATTR type VKAPI_CALL hook_##name(__VA_ARGS__)

// ---------------------------------------------------------------- memory and buffers

RPM_VK(VkResult, AllocateMemory, VkDevice h, const VkMemoryAllocateInfo* i, const VkAllocationCallbacks* a, VkDeviceMemory* out) { RPM_DEVICE(h); const VkResult r = d.n.AllocateMemory(h, i, a, out); if (r == VK_SUCCESS) d.memory[*out] = { i->allocationSize, i->memoryTypeIndex, nullptr }; return r; }
RPM_VK(void, FreeMemory, VkDevice h, VkDeviceMemory m, const VkAllocationCallbacks* a) { RPM_DEVICE(h); d.memory.erase(m); d.n.FreeMemory(h, m, a); }
// Memory stays mapped, all of it, so that it can be read when the game has unmapped it.
RPM_VK(VkResult, MapMemory, VkDevice h, VkDeviceMemory m, VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags flags, void** out) {
  RPM_DEVICE(h); Memory* o = find(d.memory, m); if (!o) return d.n.MapMemory(h, m, offset, size, flags, out);
  if (!o->map) { void* p = nullptr; const VkResult r = d.n.MapMemory(h, m, 0, VK_WHOLE_SIZE, flags, &p); if (r != VK_SUCCESS) return d.n.MapMemory(h, m, offset, size, flags, out); o->map = static_cast<uint8_t*>(p); }
  *out = o->map + offset; return VK_SUCCESS;
}
RPM_VK(void, UnmapMemory, VkDevice h, VkDeviceMemory m) { RPM_DEVICE(h); if (Memory* o = find(d.memory, m); !o || !o->map) d.n.UnmapMemory(h, m); }
RPM_VK(VkResult, CreateBuffer, VkDevice h, const VkBufferCreateInfo* i, const VkAllocationCallbacks* a, VkBuffer* out) { RPM_DEVICE(h); 
  const bool made = (i->usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) && (i->usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT); VkBufferCreateInfo own = *i; if (made) own.usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  const VkResult r = d.n.CreateBuffer(h, &own, a, out); if (r == VK_SUCCESS) { Buffer& b = d.buffers[*out] = {}; b.serial = ++g_serial; b.size = i->size; b.usage = i->usage; b.readBack = made; } return r;
}
RPM_VK(void, DestroyBuffer, VkDevice h, VkBuffer b, const VkAllocationCallbacks* a) { RPM_DEVICE(h); d.buffers.erase(b);
  if (d.wanted.erase(b)) for (auto& r : d.readings) if (r.slot.busy) { d.n.WaitForFences(h, 1, &r.slot.fence, VK_TRUE, 2000000000ull); }   // a copy of it can still run
  d.n.DestroyBuffer(h, b, a); }
void bound(Device& d, VkBuffer b, VkDeviceMemory m, VkDeviceSize offset) { if (Buffer* o = find(d.buffers, b)) { o->memory = m; o->offset = offset; } }
RPM_VK(VkResult, BindBufferMemory, VkDevice h, VkBuffer b, VkDeviceMemory m, VkDeviceSize offset) { RPM_DEVICE(h); const VkResult r = d.n.BindBufferMemory(h, b, m, offset); if (r == VK_SUCCESS) bound(d, b, m, offset); return r; }
RPM_VK(VkResult, BindBufferMemory2, VkDevice h, uint32_t n, const VkBindBufferMemoryInfo* i) { RPM_DEVICE(h); const VkResult r = d.n.BindBufferMemory2(h, n, i); if (r == VK_SUCCESS) for (uint32_t k = 0; k < n; ++k) bound(d, i[k].buffer, i[k].memory, i[k].memoryOffset); return r; }

// ---------------------------------------------------------------- images, samplers, shaders

RPM_VK(VkResult, CreateImage, VkDevice h, const VkImageCreateInfo* i, const VkAllocationCallbacks* a, VkImage* out) {
  RPM_DEVICE(h); const VkResult r = d.n.CreateImage(h, i, a, out);
  if (r == VK_SUCCESS) { Image& o = d.images[*out] = {}; o.serial = ++g_serial; o.format = i->format; o.width = i->extent.width; o.height = i->extent.height; o.layers = i->arrayLayers; o.plain = i->imageType == VK_IMAGE_TYPE_2D && i->samples == VK_SAMPLE_COUNT_1_BIT && !(i->flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT); }
  return r;
}
void imageGone(Device& d, VkImage i) { if (Image* o = find(d.images, i)) { if (o->texture) g_deadTextures.push_back(o->texture); d.images.erase(i); } }
RPM_VK(void, DestroyImage, VkDevice h, VkImage i, const VkAllocationCallbacks* a) { RPM_DEVICE(h); imageGone(d, i); d.n.DestroyImage(h, i, a); }
RPM_VK(VkResult, CreateImageView, VkDevice h, const VkImageViewCreateInfo* i, const VkAllocationCallbacks* a, VkImageView* out) { RPM_DEVICE(h); const VkResult r = d.n.CreateImageView(h, i, a, out); if (r == VK_SUCCESS) d.views[*out] = { i->image, i->format }; return r; }
RPM_VK(void, DestroyImageView, VkDevice h, VkImageView v, const VkAllocationCallbacks* a) { RPM_DEVICE(h); d.views.erase(v); d.n.DestroyImageView(h, v, a); }
RPM_VK(VkResult, CreateSampler, VkDevice h, const VkSamplerCreateInfo* i, const VkAllocationCallbacks* a, VkSampler* out) { RPM_DEVICE(h); const VkResult r = d.n.CreateSampler(h, i, a, out); if (r == VK_SUCCESS) d.samplers[*out] = { i->magFilter == VK_FILTER_NEAREST, i->addressModeU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, i->addressModeV == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE }; return r; }
RPM_VK(void, DestroySampler, VkDevice h, VkSampler s, const VkAllocationCallbacks* a) { RPM_DEVICE(h); d.samplers.erase(s); d.n.DestroySampler(h, s, a); }
RPM_VK(VkResult, CreateShaderModule, VkDevice h, const VkShaderModuleCreateInfo* i, const VkAllocationCallbacks* a, VkShaderModule* out) { RPM_DEVICE(h); const VkResult r = d.n.CreateShaderModule(h, i, a, out); if (r == VK_SUCCESS) { auto m = std::make_shared<Module>(); m->words.assign(i->pCode, i->pCode + i->codeSize / 4); d.modules[*out] = std::move(m); } return r; }
RPM_VK(void, DestroyShaderModule, VkDevice h, VkShaderModule m, const VkAllocationCallbacks* a) { RPM_DEVICE(h); d.modules.erase(m); d.n.DestroyShaderModule(h, m, a); }

// ---------------------------------------------------------------- descriptors

RPM_VK(VkResult, CreateDescriptorSetLayout, VkDevice h, const VkDescriptorSetLayoutCreateInfo* i, const VkAllocationCallbacks* a, VkDescriptorSetLayout* out) {
  RPM_DEVICE(h); const VkResult r = d.n.CreateDescriptorSetLayout(h, i, a, out); if (r != VK_SUCCESS) return r;
  auto l2 = std::make_shared<SetLayout>(); for (uint32_t k = 0; k < i->bindingCount; ++k) { const auto& b = i->pBindings[k]; auto& to = l2->bindings[b.binding]; to.type = b.descriptorType; to.count = b.descriptorCount; if (b.pImmutableSamplers && (b.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER || b.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)) to.fixed.assign(b.pImmutableSamplers, b.pImmutableSamplers + b.descriptorCount); }
  d.setLayouts[*out] = std::move(l2); return r;
}
RPM_VK(void, DestroyDescriptorSetLayout, VkDevice h, VkDescriptorSetLayout l2, const VkAllocationCallbacks* a) { RPM_DEVICE(h); d.setLayouts.erase(l2); d.n.DestroyDescriptorSetLayout(h, l2, a); }
RPM_VK(VkResult, CreatePipelineLayout, VkDevice h, const VkPipelineLayoutCreateInfo* i, const VkAllocationCallbacks* a, VkPipelineLayout* out) { RPM_DEVICE(h); const VkResult r = d.n.CreatePipelineLayout(h, i, a, out); if (r == VK_SUCCESS) { Layout& o = d.layouts[*out] = {}; for (uint32_t k = 0; k < i->setLayoutCount; ++k) { auto* s = find(d.setLayouts, i->pSetLayouts[k]); o.sets.push_back(s ? *s : nullptr); } } return r; }
RPM_VK(void, DestroyPipelineLayout, VkDevice h, VkPipelineLayout p, const VkAllocationCallbacks* a) { RPM_DEVICE(h); d.layouts.erase(p); d.n.DestroyPipelineLayout(h, p, a); }
RPM_VK(VkResult, AllocateDescriptorSets, VkDevice h, const VkDescriptorSetAllocateInfo* i, VkDescriptorSet* out) {
  RPM_DEVICE(h); const VkResult r = d.n.AllocateDescriptorSets(h, i, out); if (r != VK_SUCCESS) return r;
  for (uint32_t k = 0; k < i->descriptorSetCount; ++k) {
    Set& s = d.sets[out[k]] = {}; auto* l2 = find(d.setLayouts, i->pSetLayouts[k]); s.layout = l2 ? *l2 : nullptr;
    if (s.layout) for (auto& [number, b] : s.layout->bindings) if (!b.fixed.empty()) { auto& list = s.bindings[number]; list.resize(b.fixed.size()); for (size_t f = 0; f < b.fixed.size(); ++f) list[f].sampler = b.fixed[f]; }
  }
  return r;
}
void writeDescriptor(Device& d, VkDescriptorSet set, uint32_t binding, uint32_t element, VkDescriptorType type, const VkDescriptorImageInfo* image, const VkDescriptorBufferInfo* buffer) {
  Set* s = find(d.sets, set); if (!s || element > 4096) return; const SetLayout::Binding* b = s->layout ? find(s->layout->bindings, binding) : nullptr;
  auto& list = s->bindings[binding]; if (list.size() <= element) list.resize(element + 1); Descriptor& to = list[element];
  switch (type) {
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC: case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: if (buffer) { to.buffer = buffer->buffer; to.offset = buffer->offset; to.range = buffer->range; } break;
    case VK_DESCRIPTOR_TYPE_SAMPLER: case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE: case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: if (image) { if (type != VK_DESCRIPTOR_TYPE_SAMPLER) to.view = image->imageView; if (type != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE && type != VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT && !(b && !b->fixed.empty())) to.sampler = image->sampler; } break;
    default: break;
  }
}
RPM_VK(void, UpdateDescriptorSets, VkDevice h, uint32_t writes, const VkWriteDescriptorSet* w, uint32_t copies, const VkCopyDescriptorSet* c) {
  RPM_DEVICE(h); d.n.UpdateDescriptorSets(h, writes, w, copies, c);
  for (uint32_t i = 0; i < writes; ++i) for (uint32_t k = 0; k < w[i].descriptorCount; ++k) writeDescriptor(d, w[i].dstSet, w[i].dstBinding, w[i].dstArrayElement + k, w[i].descriptorType, w[i].pImageInfo ? w[i].pImageInfo + k : nullptr, w[i].pBufferInfo ? w[i].pBufferInfo + k : nullptr);
  for (uint32_t i = 0; i < copies; ++i) if (Set *from = find(d.sets, c[i].srcSet), *to = find(d.sets, c[i].dstSet); from && to) { const auto source = from->bindings[c[i].srcBinding]; auto& list = to->bindings[c[i].dstBinding]; if (list.size() < c[i].dstArrayElement + c[i].descriptorCount) list.resize(c[i].dstArrayElement + c[i].descriptorCount); for (uint32_t k = 0; k < c[i].descriptorCount && c[i].srcArrayElement + k < source.size(); ++k) list[c[i].dstArrayElement + k] = source[c[i].srcArrayElement + k]; }
}
RPM_VK(VkResult, CreateDescriptorUpdateTemplate, VkDevice h, const VkDescriptorUpdateTemplateCreateInfo* i, const VkAllocationCallbacks* a, VkDescriptorUpdateTemplate* out) { RPM_DEVICE(h); const VkResult r = d.n.CreateDescriptorUpdateTemplate(h, i, a, out); if (r == VK_SUCCESS) d.templates[*out].assign(i->pDescriptorUpdateEntries, i->pDescriptorUpdateEntries + i->descriptorUpdateEntryCount); return r; }
RPM_VK(void, DestroyDescriptorUpdateTemplate, VkDevice h, VkDescriptorUpdateTemplate t, const VkAllocationCallbacks* a) { RPM_DEVICE(h); d.templates.erase(t); d.n.DestroyDescriptorUpdateTemplate(h, t, a); }
RPM_VK(void, UpdateDescriptorSetWithTemplate, VkDevice h, VkDescriptorSet s, VkDescriptorUpdateTemplate t, const void* data) {
  RPM_DEVICE(h); d.n.UpdateDescriptorSetWithTemplate(h, s, t, data);
  if (auto* entries = find(d.templates, t)) for (const auto& e : *entries) for (uint32_t k = 0; k < e.descriptorCount; ++k) { const auto* p = static_cast<const uint8_t*>(data) + e.offset + k * e.stride; writeDescriptor(d, s, e.dstBinding, e.dstArrayElement + k, e.descriptorType, reinterpret_cast<const VkDescriptorImageInfo*>(p), reinterpret_cast<const VkDescriptorBufferInfo*>(p)); }
}

// ---------------------------------------------------------------- passes and pipelines

template <typename Info> void keepPass(Device& d, const Info* i, VkRenderPass handle) {
  auto p = std::make_shared<RenderPass>();
  for (uint32_t k = 0; k < i->attachmentCount; ++k) { const auto& a = i->pAttachments[k]; p->formats.push_back(a.format); p->shown.push_back(a.finalLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR); p->depthCleared.push_back(a.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR); }
  for (uint32_t k = 0; k < i->subpassCount; ++k) { Subpass s; const auto& from = i->pSubpasses[k]; for (uint32_t c = 0; c < from.colorAttachmentCount; ++c) s.colors.push_back(from.pColorAttachments[c].attachment); if (from.pDepthStencilAttachment && p->depth < 0 && from.pDepthStencilAttachment->attachment != VK_ATTACHMENT_UNUSED) p->depth = int(from.pDepthStencilAttachment->attachment); p->subpasses.push_back(s); }
  d.renderPasses[handle] = std::move(p);
}
RPM_VK(VkResult, CreateRenderPass, VkDevice h, const VkRenderPassCreateInfo* i, const VkAllocationCallbacks* a, VkRenderPass* out) { RPM_DEVICE(h); const VkResult r = d.n.CreateRenderPass(h, i, a, out); if (r == VK_SUCCESS) keepPass(d, i, *out); return r; }
RPM_VK(VkResult, CreateRenderPass2, VkDevice h, const VkRenderPassCreateInfo2* i, const VkAllocationCallbacks* a, VkRenderPass* out) { RPM_DEVICE(h); const VkResult r = d.n.CreateRenderPass2(h, i, a, out); if (r == VK_SUCCESS) keepPass(d, i, *out); return r; }
RPM_VK(void, DestroyRenderPass, VkDevice h, VkRenderPass p, const VkAllocationCallbacks* a) {
  RPM_DEVICE(h); d.renderPasses.erase(p); const std::string key(reinterpret_cast<const char*>(&p), sizeof(p));   // another pass can get the same handle
  if (p) for (auto it = d.overlays.begin(); it != d.overlays.end();) if (!it->first.compare(0, key.size(), key)) { if (it->second) { const VkPipeline old = it->second; d.later.push_back({ g_frame + 8, [&d, old] { d.n.DestroyPipeline(d.handle, old, nullptr); } }); } it = d.overlays.erase(it); } else ++it;
  d.n.DestroyRenderPass(h, p, a);
}
RPM_VK(VkResult, CreateFramebuffer, VkDevice h, const VkFramebufferCreateInfo* i, const VkAllocationCallbacks* a, VkFramebuffer* out) { RPM_DEVICE(h); const VkResult r = d.n.CreateFramebuffer(h, i, a, out); if (r == VK_SUCCESS) { Framebuffer& f = d.framebuffers[*out] = {}; if (i->pAttachments && !(i->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT)) f.views.assign(i->pAttachments, i->pAttachments + i->attachmentCount); f.width = i->width; f.height = i->height; } return r; }
RPM_VK(void, DestroyFramebuffer, VkDevice h, VkFramebuffer f, const VkAllocationCallbacks* a) { RPM_DEVICE(h); d.framebuffers.erase(f); d.n.DestroyFramebuffer(h, f, a); }

RPM_VK(VkResult, CreateGraphicsPipelines, VkDevice h, VkPipelineCache cache, uint32_t n, const VkGraphicsPipelineCreateInfo* all, const VkAllocationCallbacks* a, VkPipeline* out) {
  Device* device; { Lock l(g_lock); device = deviceOf(h); } const VkResult r = device->n.CreateGraphicsPipelines(h, cache, n, all, a, out);   // takes long, so other threads go on
  Lock l(g_lock); Device& d = *device;
  for (uint32_t k = 0; k < n; ++k) if (out[k]) {
    const VkGraphicsPipelineCreateInfo& i = all[k]; auto p = std::make_shared<Pipeline>(); std::set<VkDynamicState> dynamic; if (i.pDynamicState) dynamic.insert(i.pDynamicState->pDynamicStates, i.pDynamicState->pDynamicStates + i.pDynamicState->dynamicStateCount);
    for (uint32_t s = 0; s < i.stageCount; ++s) {
      const VkPipelineShaderStageCreateInfo& from = i.pStages[s]; if (from.stage != VK_SHADER_STAGE_VERTEX_BIT && from.stage != VK_SHADER_STAGE_FRAGMENT_BIT) continue;
      Pipeline::Stage& to = from.stage == VK_SHADER_STAGE_VERTEX_BIT ? p->vertex : p->fragment; to.entry = from.pName ? from.pName : "main"; if (auto* m = find(d.modules, from.module)) to.module = *m;
      if (!to.module) for (auto* e = static_cast<const VkBaseInStructure*>(from.pNext); e; e = e->pNext) if (e->sType == VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO) { auto* c = reinterpret_cast<const VkShaderModuleCreateInfo*>(e); to.module = std::make_shared<Module>(); to.module->words.assign(c->pCode, c->pCode + c->codeSize / 4); }
      if (from.pSpecializationInfo) for (uint32_t c = 0; c < from.pSpecializationInfo->mapEntryCount; ++c) { const auto& e = from.pSpecializationInfo->pMapEntries[c]; const auto* data = static_cast<const uint8_t*>(from.pSpecializationInfo->pData) + e.offset; std::vector<uint8_t> v(data, data + e.size); v.resize(std::max<size_t>(v.size(), 4)); to.constants[e.constantID] = v; }
    }
    if (i.pVertexInputState) {
      for (uint32_t c = 0; c < i.pVertexInputState->vertexBindingDescriptionCount; ++c) { const auto& b = i.pVertexInputState->pVertexBindingDescriptions[c]; p->bindings[b.binding] = { b.stride, b.inputRate == VK_VERTEX_INPUT_RATE_INSTANCE }; }
      for (uint32_t c = 0; c < i.pVertexInputState->vertexAttributeDescriptionCount; ++c) { const auto& b = i.pVertexInputState->pVertexAttributeDescriptions[c]; p->attributes.push_back({ b.location, b.binding, b.offset, b.format }); }
    }
    if (i.pInputAssemblyState) p->topology = i.pInputAssemblyState->topology;
    if (i.pRasterizationState) { p->cull = i.pRasterizationState->cullMode; p->front = i.pRasterizationState->frontFace; }
    const bool drawn = !(i.pRasterizationState && i.pRasterizationState->rasterizerDiscardEnable && !dynamic.count(VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE));
    if (drawn && i.pMultisampleState) p->samples = i.pMultisampleState->rasterizationSamples;
    if (drawn && i.pDepthStencilState) { const auto& s = *i.pDepthStencilState; p->depthTest = s.depthTestEnable; p->depthWrite = s.depthTestEnable && s.depthWriteEnable; p->reversed = s.depthCompareOp == VK_COMPARE_OP_GREATER || s.depthCompareOp == VK_COMPARE_OP_GREATER_OR_EQUAL; }
    if (drawn && i.pColorBlendState && i.pColorBlendState->attachmentCount && i.pColorBlendState->pAttachments) { const auto& s = i.pColorBlendState->pAttachments[0]; p->blend = s.blendEnable; p->src = s.srcColorBlendFactor; p->dst = s.dstColorBlendFactor; p->colorWrite = s.colorWriteMask & 7; }
    if (drawn && i.pViewportState && !dynamic.count(VK_DYNAMIC_STATE_VIEWPORT) && i.pViewportState->pViewports && i.pViewportState->viewportCount) { p->ownViewport = true; p->upsideDown = i.pViewportState->pViewports[0].height < 0; }
    d.pipelines[out[k]] = std::move(p);
  }
  return r;
}
RPM_VK(void, DestroyPipeline, VkDevice h, VkPipeline p, const VkAllocationCallbacks* a) { RPM_DEVICE(h); if (auto* o = find(d.pipelines, p)) { if ((*o)->program) g_deadPrograms.push_back((*o)->program); (*o)->program = 0; d.pipelines.erase(p); } d.n.DestroyPipeline(h, p, a); }

// ---------------------------------------------------------------- recording

RPM_VK(VkResult, AllocateCommandBuffers, VkDevice h, const VkCommandBufferAllocateInfo* i, VkCommandBuffer* out) { RPM_DEVICE(h); const VkResult r = d.n.AllocateCommandBuffers(h, i, out); if (r == VK_SUCCESS) for (uint32_t k = 0; k < i->commandBufferCount; ++k) d.commands[out[k]] = std::make_unique<Commands>(); return r; }
RPM_VK(void, FreeCommandBuffers, VkDevice h, VkCommandPool p, uint32_t n, const VkCommandBuffer* c) { RPM_DEVICE(h); for (uint32_t i = 0; i < n; ++i) d.commands.erase(c[i]); d.n.FreeCommandBuffers(h, p, n, c); }

#define RPM_COMMANDS(handle) RPM_DEVICE(handle); auto& slot_ = d.commands[handle]; if (!slot_) slot_ = std::make_unique<Commands>(); Commands& c = *slot_

RPM_VK(VkResult, BeginCommandBuffer, VkCommandBuffer h, const VkCommandBufferBeginInfo* i) {
  RPM_COMMANDS(h); c = Commands();
  if (i->pInheritanceInfo && (i->flags & VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT) && i->pInheritanceInfo->renderPass) {
    // The commands go on inside of a pass that another command buffer begins.
    Pass& p = c.pass; p.on = p.secondary = true; p.renderPass = i->pInheritanceInfo->renderPass; p.subpass = i->pInheritanceInfo->subpass; if (auto* o = find(d.renderPasses, p.renderPass)) p.info = *o;
    if (auto* f = find(d.framebuffers, i->pInheritanceInfo->framebuffer)) { p.views = f->views; p.width = f->width; p.height = f->height; }
  }
  if (c.pass.info) enterSubpass(d, h, c, false);
  return d.n.BeginCommandBuffer(h, i);
}

RPM_VK(void, CmdBindPipeline, VkCommandBuffer h, VkPipelineBindPoint point, VkPipeline p) { RPM_COMMANDS(h); d.n.CmdBindPipeline(h, point, p); if (point != VK_PIPELINE_BIND_POINT_GRAPHICS) return; auto* o = find(d.pipelines, p); c.state.pipeline = o ? *o : nullptr; c.bound = p; c.changed(); }
RPM_VK(void, CmdBindDescriptorSets, VkCommandBuffer h, VkPipelineBindPoint point, VkPipelineLayout layout, uint32_t first, uint32_t n, const VkDescriptorSet* sets, uint32_t offsets, const uint32_t* offset) {
  RPM_COMMANDS(h); d.n.CmdBindDescriptorSets(h, point, layout, first, n, sets, offsets, offset); if (point != VK_PIPELINE_BIND_POINT_GRAPHICS) return;
  uint32_t at = 0; for (uint32_t i = 0; i < n && first + i < c.state.sets.size(); ++i) {
    BoundSet& s = c.state.sets[first + i]; s.set = sets[i]; s.layout = layout; s.offsets.clear(); Set* o = find(d.sets, sets[i]); if (!o || !o->layout) continue;
    for (auto& [number, b] : o->layout->bindings) if (b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || b.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) for (uint32_t k = 0; k < b.count && at < offsets; ++k) s.offsets.push_back(offset[at++]);
  }
  c.changed();
}
RPM_VK(void, CmdBindVertexBuffers, VkCommandBuffer h, uint32_t first, uint32_t n, const VkBuffer* b, const VkDeviceSize* o) { RPM_COMMANDS(h); d.n.CmdBindVertexBuffers(h, first, n, b, o); for (uint32_t i = 0; i < n && first + i < std::size(c.state.vertices); ++i) c.state.vertices[first + i] = { b[i], o[i], -1 }; c.changed(); }
RPM_VK(void, CmdBindVertexBuffers2, VkCommandBuffer h, uint32_t first, uint32_t n, const VkBuffer* b, const VkDeviceSize* o, const VkDeviceSize* sizes, const VkDeviceSize* strides) { RPM_COMMANDS(h); d.n.CmdBindVertexBuffers2(h, first, n, b, o, sizes, strides); for (uint32_t i = 0; i < n && first + i < std::size(c.state.vertices); ++i) c.state.vertices[first + i] = { b[i], o[i], strides ? int64_t(strides[i]) : -1 }; c.changed(); }
RPM_VK(void, CmdBindIndexBuffer, VkCommandBuffer h, VkBuffer b, VkDeviceSize o, VkIndexType t) { RPM_COMMANDS(h); d.n.CmdBindIndexBuffer(h, b, o, t); c.state.indices = b; c.state.indexOffset = o; c.state.indexType = t; c.changed(); }
RPM_VK(void, CmdPushConstants, VkCommandBuffer h, VkPipelineLayout layout, VkShaderStageFlags stages, uint32_t offset, uint32_t size, const void* values) {
  RPM_COMMANDS(h); d.n.CmdPushConstants(h, layout, stages, offset, size, values); if (offset + size > c.state.push.size() || !(stages & VK_SHADER_STAGE_ALL_GRAPHICS)) return;
  std::memcpy(c.state.push.data() + offset, values, size); c.changed(); for (auto& p : c.pushes) if (p.layout == layout && p.stages == stages && p.offset == offset && p.size == size) return;
  if (!c.pushes.empty() && c.pushes[0].layout != layout) c.pushes.clear(); c.pushes.push_back({ layout, stages, offset, size });
}
RPM_VK(void, CmdSetViewport, VkCommandBuffer h, uint32_t first, uint32_t n, const VkViewport* v) { RPM_COMMANDS(h); d.n.CmdSetViewport(h, first, n, v); if (c.viewports.size() < first + n) c.viewports.resize(first + n); std::copy(v, v + n, c.viewports.begin() + first); if (!first && n) { c.state.upsideDown = v[0].height < 0; const float h2 = std::fabs(v[0].height); const int area[4] = { int(v[0].x), int(v[0].height < 0 ? v[0].y - h2 : v[0].y), int(v[0].width), int(h2) }; std::copy(area, area + 4, c.state.area); } c.changed(); }
RPM_VK(void, CmdSetScissor, VkCommandBuffer h, uint32_t first, uint32_t n, const VkRect2D* s) { RPM_COMMANDS(h); d.n.CmdSetScissor(h, first, n, s); if (c.scissors.size() < first + n) c.scissors.resize(first + n); std::copy(s, s + n, c.scissors.begin() + first); }
// The rest of the state only matters for giving it back.
RPM_VK(void, CmdSetLineWidth, VkCommandBuffer h, float w) { RPM_COMMANDS(h); auto f = [n = &d.n, h, w] { n->CmdSetLineWidth(h, w); }; f(); c.dynamic[0] = f; }
RPM_VK(void, CmdSetDepthBias, VkCommandBuffer h, float a, float b, float s) { RPM_COMMANDS(h); auto f = [n = &d.n, h, a, b, s] { n->CmdSetDepthBias(h, a, b, s); }; f(); c.dynamic[1] = f; }
RPM_VK(void, CmdSetBlendConstants, VkCommandBuffer h, const float k[4]) { RPM_COMMANDS(h); auto f = [n = &d.n, h, v = std::array<float, 4>{ k[0], k[1], k[2], k[3] }] { n->CmdSetBlendConstants(h, v.data()); }; f(); c.dynamic[2] = f; }
RPM_VK(void, CmdSetDepthBounds, VkCommandBuffer h, float a, float b) { RPM_COMMANDS(h); auto f = [n = &d.n, h, a, b] { n->CmdSetDepthBounds(h, a, b); }; f(); c.dynamic[3] = f; }
RPM_VK(void, CmdSetStencilCompareMask, VkCommandBuffer h, VkStencilFaceFlags s, uint32_t v) { RPM_COMMANDS(h); auto f = [n = &d.n, h, s, v] { n->CmdSetStencilCompareMask(h, s, v); }; f(); c.dynamic[10 + int(s)] = f; }
RPM_VK(void, CmdSetStencilWriteMask, VkCommandBuffer h, VkStencilFaceFlags s, uint32_t v) { RPM_COMMANDS(h); auto f = [n = &d.n, h, s, v] { n->CmdSetStencilWriteMask(h, s, v); }; f(); c.dynamic[20 + int(s)] = f; }
RPM_VK(void, CmdSetStencilReference, VkCommandBuffer h, VkStencilFaceFlags s, uint32_t v) { RPM_COMMANDS(h); auto f = [n = &d.n, h, s, v] { n->CmdSetStencilReference(h, s, v); }; f(); c.dynamic[30 + int(s)] = f; }

// Called for each subpass of the game, before its first draw.
void enterSubpass(Device& d, VkCommandBuffer, Commands& c, bool first) {
  Pass& p = c.pass; if (!p.info || p.subpass >= p.info->subpasses.size()) { p.on = false; return; }
  const Subpass& s = p.info->subpasses[p.subpass]; p.hasColor = !s.colors.empty() && s.colors[0] != VK_ATTACHMENT_UNUSED; p.color = VK_NULL_HANDLE; p.screen = false; VkFormat format = VK_FORMAT_UNDEFINED;
  if (p.hasColor && s.colors[0] < p.views.size()) if (View* v = find(d.views, p.views[s.colors[0]])) { p.color = v->image; format = v->format; if (Image* i = find(d.images, v->image)) p.screen = i->screen; }
  if (p.hasColor && p.views.empty()) { p.screen = p.info->shown[s.colors[0]]; format = p.info->formats[s.colors[0]]; }
  // With several samples, the picture reaches the screen when the pass ends.
  if (p.hasColor && !p.screen) for (size_t i = 0; i < p.views.size(); ++i) if (View* v = find(d.views, p.views[i])) if (Image* o = find(d.images, v->image); o && o->screen) { p.screen = true; p.color = v->image; format = v->format; }
  p.linear = isLinear(format); c.sharedPass = std::make_shared<const Pass>(p);
  if (first) { Event e; e.kind = Event::kPass; e.pass = c.sharedPass; c.events.push_back(e); if (p.info->depth >= 0 && p.info->depthCleared[size_t(p.info->depth)]) { e.kind = Event::kDepthCleared; c.events.push_back(std::move(e)); } }
}
void beginPass(Device& d, VkCommandBuffer h, Commands& c, const VkRenderPassBeginInfo* i) {
  Pass& p = c.pass = {}; c.scene = {}; p.on = true; p.renderPass = i->renderPass; if (auto* o = find(d.renderPasses, i->renderPass)) p.info = *o;
  if (auto* f = find(d.framebuffers, i->framebuffer)) { p.views = f->views; p.width = f->width; p.height = f->height; }
  for (auto* e = static_cast<const VkBaseInStructure*>(i->pNext); e; e = e->pNext) if (e->sType == VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO) { auto* a = reinterpret_cast<const VkRenderPassAttachmentBeginInfo*>(e); p.views.assign(a->pAttachments, a->pAttachments + a->attachmentCount); }
  enterSubpass(d, h, c, true);
}
// A game whose display does not begin with a flat draw, or that has none, gets the picture at the end of the pass that is shown.
void leavePass(Device& d, VkCommandBuffer h, Commands& c) { inject(d, h, c); }

RPM_VK(void, CmdBeginRenderPass, VkCommandBuffer h, const VkRenderPassBeginInfo* i, VkSubpassContents contents) { RPM_COMMANDS(h); d.n.CmdBeginRenderPass(h, i, contents); beginPass(d, h, c, i); if (contents != VK_SUBPASS_CONTENTS_INLINE) c.pass.secondary = true; }
RPM_VK(void, CmdBeginRenderPass2, VkCommandBuffer h, const VkRenderPassBeginInfo* i, const VkSubpassBeginInfo* s) { RPM_COMMANDS(h); d.n.CmdBeginRenderPass2(h, i, s); beginPass(d, h, c, i); if (s->contents != VK_SUBPASS_CONTENTS_INLINE) c.pass.secondary = true; }
RPM_VK(void, CmdNextSubpass, VkCommandBuffer h, VkSubpassContents contents) { RPM_COMMANDS(h); d.n.CmdNextSubpass(h, contents); ++c.pass.subpass; enterSubpass(d, h, c, false); }
RPM_VK(void, CmdNextSubpass2, VkCommandBuffer h, const VkSubpassBeginInfo* b, const VkSubpassEndInfo* e) { RPM_COMMANDS(h); d.n.CmdNextSubpass2(h, b, e); ++c.pass.subpass; enterSubpass(d, h, c, false); }
RPM_VK(void, CmdEndRenderPass, VkCommandBuffer h) { RPM_COMMANDS(h); if (!c.pass.secondary) leavePass(d, h, c); d.n.CmdEndRenderPass(h); c.pass = {}; }
RPM_VK(void, CmdEndRenderPass2, VkCommandBuffer h, const VkSubpassEndInfo* e) { RPM_COMMANDS(h); if (!c.pass.secondary) leavePass(d, h, c); d.n.CmdEndRenderPass2(h, e); c.pass = {}; }
RPM_VK(void, CmdBeginRendering, VkCommandBuffer h, const VkRenderingInfo* i) {
  RPM_COMMANDS(h); d.n.CmdBeginRendering(h, i); Pass& p = c.pass = {}; c.scene = {}; p.on = true; p.width = i->renderArea.extent.width + uint32_t(i->renderArea.offset.x); p.height = i->renderArea.extent.height + uint32_t(i->renderArea.offset.y); p.secondary = (i->flags & VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT) != 0;
  for (uint32_t k = 0; k < i->colorAttachmentCount; ++k) { const auto& a = i->pColorAttachments[k]; View* v = find(d.views, a.imageView); p.formats.push_back(v ? v->format : VK_FORMAT_UNDEFINED); if (k || !v) continue; p.hasColor = true; p.color = v->image; p.linear = isLinear(v->format); if (Image* o = find(d.images, v->image)) p.screen = o->screen; if (a.resolveMode) if (View* r = find(d.views, a.resolveImageView)) if (Image* o = find(d.images, r->image); o && o->screen) { p.screen = true; p.color = r->image; } }
  auto format = [&](const VkRenderingAttachmentInfo* a) { View* v = a ? find(d.views, a->imageView) : nullptr; return v ? v->format : VK_FORMAT_UNDEFINED; }; p.depth = format(i->pDepthAttachment); p.stencil = format(i->pStencilAttachment);
  c.sharedPass = std::make_shared<const Pass>(p); if (i->flags & VK_RENDERING_RESUMING_BIT) return;
  Event e; e.kind = Event::kPass; e.pass = c.sharedPass; c.events.push_back(e); if (i->pDepthAttachment && i->pDepthAttachment->loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) { e.kind = Event::kDepthCleared; c.events.push_back(std::move(e)); }
}
RPM_VK(void, CmdEndRendering, VkCommandBuffer h) { RPM_COMMANDS(h); if (!c.pass.secondary) leavePass(d, h, c); d.n.CmdEndRendering(h); c.pass = {}; }
RPM_VK(void, CmdClearAttachments, VkCommandBuffer h, uint32_t n, const VkClearAttachment* a, uint32_t rects, const VkClearRect* r) { RPM_COMMANDS(h); d.n.CmdClearAttachments(h, n, a, rects, r); for (uint32_t i = 0; i < n; ++i) if (a[i].aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT && c.sharedPass) { Event e; e.kind = Event::kDepthCleared; e.pass = c.sharedPass; c.events.push_back(std::move(e)); } }

// Writes a draw down, and puts the picture before it when it begins the display.
bool recordDraw(Device& d, VkCommandBuffer h, Commands& c, uint32_t count, uint32_t instances, uint32_t first, int32_t base, bool indexed) {
  const int kind = c.state.pipeline ? int(c.state.pipeline->seenAs) : kUnknown; if (kind == kScene) { ++g_sceneDraws; const int* a = c.state.area; if (a[2] > 0 && a[3] > 0 && a[0] >= 0 && a[1] >= 0) c.scene = { { a[0], a[1] }, { uint32_t(a[2]), uint32_t(a[3]) } }; } else if (kind == kFlat) inject(d, h, c);
  if (!c.shared) c.shared = std::make_shared<const State>(c.state);
  Event e; e.kind = Event::kDraw; e.state = c.shared; e.pass = c.sharedPass; e.count = count; e.instances = instances; e.first = first; e.baseVertex = base; e.indexed = indexed; c.events.push_back(std::move(e)); return true;
}
RPM_VK(void, CmdDraw, VkCommandBuffer h, uint32_t n, uint32_t instances, uint32_t first, uint32_t firstInstance) { RPM_COMMANDS(h); recordDraw(d, h, c, n, instances, first, 0, false); d.n.CmdDraw(h, n, instances, first, firstInstance); }
RPM_VK(void, CmdDrawIndexed, VkCommandBuffer h, uint32_t n, uint32_t instances, uint32_t first, int32_t base, uint32_t firstInstance) { RPM_COMMANDS(h); recordDraw(d, h, c, n, instances, first, base, true); d.n.CmdDrawIndexed(h, n, instances, first, base, firstInstance); }

RPM_VK(void, CmdCopyBuffer, VkCommandBuffer h, VkBuffer from, VkBuffer to, uint32_t n, const VkBufferCopy* r) { RPM_COMMANDS(h); d.n.CmdCopyBuffer(h, from, to, n, r); Event e; e.kind = Event::kCopyBuffer; e.from = from; e.to = to; e.buffers.assign(r, r + n); c.events.push_back(std::move(e)); }
RPM_VK(void, CmdCopyBuffer2, VkCommandBuffer h, const VkCopyBufferInfo2* i) { RPM_COMMANDS(h); d.n.CmdCopyBuffer2(h, i); Event e; e.kind = Event::kCopyBuffer; e.from = i->srcBuffer; e.to = i->dstBuffer; for (uint32_t k = 0; k < i->regionCount; ++k) e.buffers.push_back({ i->pRegions[k].srcOffset, i->pRegions[k].dstOffset, i->pRegions[k].size }); c.events.push_back(std::move(e)); }
RPM_VK(void, CmdUpdateBuffer, VkCommandBuffer h, VkBuffer to, VkDeviceSize at, VkDeviceSize size, const void* p) { RPM_COMMANDS(h); d.n.CmdUpdateBuffer(h, to, at, size, p); Event e; e.kind = Event::kUpdateBuffer; e.to = to; e.at = at; e.bytes.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + size); c.events.push_back(std::move(e)); }
RPM_VK(void, CmdCopyBufferToImage, VkCommandBuffer h, VkBuffer from, VkImage to, VkImageLayout layout, uint32_t n, const VkBufferImageCopy* r) { RPM_COMMANDS(h); d.n.CmdCopyBufferToImage(h, from, to, layout, n, r); Event e; e.kind = Event::kFillImage; e.from = from; e.image = to; e.images.assign(r, r + n); c.events.push_back(std::move(e)); }
RPM_VK(void, CmdCopyBufferToImage2, VkCommandBuffer h, const VkCopyBufferToImageInfo2* i) { RPM_COMMANDS(h); d.n.CmdCopyBufferToImage2(h, i); Event e; e.kind = Event::kFillImage; e.from = i->srcBuffer; e.image = i->dstImage; for (uint32_t k = 0; k < i->regionCount; ++k) { const auto& r = i->pRegions[k]; e.images.push_back({ r.bufferOffset, r.bufferRowLength, r.bufferImageHeight, r.imageSubresource, r.imageOffset, r.imageExtent }); } c.events.push_back(std::move(e)); }
RPM_VK(void, CmdExecuteCommands, VkCommandBuffer h, uint32_t n, const VkCommandBuffer* all) { RPM_COMMANDS(h); d.n.CmdExecuteCommands(h, n, all); for (uint32_t i = 0; i < n; ++i) { Event e; e.kind = Event::kExecute; e.other = all[i]; c.events.push_back(std::move(e)); } }

// ---------------------------------------------------------------- the queue and the screen

// Some drivers hand out another handle for the same queue each time, so the ones that the game gets are the ones to know.
RPM_VK(void, GetDeviceQueue, VkDevice h, uint32_t family, uint32_t index, VkQueue* out) { RPM_DEVICE(h); d.n.GetDeviceQueue(h, family, index, out); if (*out) d.families[*out] = family; }
RPM_VK(void, GetDeviceQueue2, VkDevice h, const VkDeviceQueueInfo2* i, VkQueue* out) { RPM_DEVICE(h); d.n.GetDeviceQueue2(h, i, out); if (*out && !i->flags) d.families[*out] = i->queueFamilyIndex; }
RPM_VK(VkResult, QueueSubmit, VkQueue q, uint32_t n, const VkSubmitInfo* s, VkFence f) { RPM_DEVICE(q); std::vector<VkCommandBuffer> all; for (uint32_t i = 0; i < n; ++i) all.insert(all.end(), s[i].pCommandBuffers, s[i].pCommandBuffers + s[i].commandBufferCount); submitted(d, q, all); const VkResult r = d.n.QueueSubmit(q, n, s, f); if (r == VK_SUCCESS) readBack(d, q); return r; }
RPM_VK(VkResult, QueueSubmit2, VkQueue q, uint32_t n, const VkSubmitInfo2* s, VkFence f) { RPM_DEVICE(q); std::vector<VkCommandBuffer> all; for (uint32_t i = 0; i < n; ++i) for (uint32_t k = 0; k < s[i].commandBufferInfoCount; ++k) all.push_back(s[i].pCommandBufferInfos[k].commandBuffer); submitted(d, q, all); const VkResult r = d.n.QueueSubmit2(q, n, s, f); if (r == VK_SUCCESS) readBack(d, q); return r; }

RPM_VK(VkResult, CreateSwapchainKHR, VkDevice h, const VkSwapchainCreateInfoKHR* i, const VkAllocationCallbacks* a, VkSwapchainKHR* out) { RPM_DEVICE(h); const VkResult r = d.n.CreateSwapchainKHR(h, i, a, out); if (r == VK_SUCCESS) { d.swapchains[*out] = { i->imageFormat, i->imageExtent.width, i->imageExtent.height, {}, i->preTransform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR ? 1 : i->preTransform == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR ? 2 : i->preTransform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR ? 3 : 0 }; g_width = int(i->imageExtent.width); g_height = int(i->imageExtent.height); logf("Vulkan: the game draws into %d x %d, format %d", g_width, g_height, int(i->imageFormat)); } return r; }
RPM_VK(VkResult, GetSwapchainImagesKHR, VkDevice h, VkSwapchainKHR s, uint32_t* n, VkImage* images) {
  RPM_DEVICE(h); const VkResult r = d.n.GetSwapchainImagesKHR(h, s, n, images); Swapchain* o = find(d.swapchains, s);
  if ((r == VK_SUCCESS || r == VK_INCOMPLETE) && images && o) { o->images.assign(images, images + *n); for (uint32_t i = 0; i < *n; ++i) { Image& m = d.images[images[i]]; if (!m.serial) m.serial = ++g_serial; m.format = o->format; m.width = o->width; m.height = o->height; m.screen = true; } }
  return r;
}
RPM_VK(void, DestroySwapchainKHR, VkDevice h, VkSwapchainKHR s, const VkAllocationCallbacks* a) {
  RPM_DEVICE(h); if (Swapchain* o = find(d.swapchains, s)) {
    bool own = false; for (VkImage i : o->images) own |= d.menus.count(i) != 0; if (own) d.n.DeviceWaitIdle(h);
    for (VkImage i : o->images) { if (Slot* m = find(d.menus, i)) { if (m->framebuffer) d.n.DestroyFramebuffer(h, m->framebuffer, nullptr); if (m->view) d.n.DestroyImageView(h, m->view, nullptr); m->framebuffer = VK_NULL_HANDLE; m->view = VK_NULL_HANDLE; destroy(d, m->staging); if (m->fence) d.n.DestroyFence(h, m->fence, nullptr); if (m->done) d.n.DestroySemaphore(h, m->done, nullptr); if (m->commands) d.n.FreeCommandBuffers(h, d.pool, 1, &m->commands); d.menus.erase(i); } imageGone(d, i); }
    d.swapchains.erase(s);
  }
  d.n.DestroySwapchainKHR(h, s, a);
}
RPM_VK(VkResult, QueuePresentKHR, VkQueue q, const VkPresentInfoKHR* i) {
  static rpm::FrameLimiter limiter;
  limiter.wait(rpm::pacing().frameRateLimit);
  RPM_DEVICE(q); Swapchain* s = i->swapchainCount ? find(d.swapchains, i->pSwapchains[0]) : nullptr; VkSemaphore done = VK_NULL_HANDLE;
  if (s && i->pImageIndices[0] < s->images.size()) {
    mirror::Menu menu; g_reader.run([&] {
      mirror::endFrame(int(s->width), int(s->height), s->turn, menu); g_wantsPicture = mirror::wantsPicture();
      if (g_frame % 60 == 0) for (auto it = g_ranges.begin(); it != g_ranges.end();) if (it->second.used + 240 < g_frame) { mirror::deleteBuffer(it->second.id); it = g_ranges.erase(it); } else ++it;
    });
    done = drawMenu(d, q, *s, s->images[i->pImageIndices[0]], menu, *i);
  }
  // A game can draw its display into the image with the scene, and then only copy that to the screen.
  { uint32_t in = 0, most = 0; for (auto& [target, n2] : g_sceneIn) if (n2 > most) { most = n2; in = target; } if (most) g_displayInScene = std::clamp(g_displayInScene + (in && g_flatIn.count(in) && !g_flatIn.count(0) ? 1 : -1), 0, 16); g_sceneIn.clear(); g_flatIn.clear(); }
  ++g_frame; g_lastSceneDraws = g_sceneDraws; g_sceneDraws = 0; static uint32_t shown = 0; shown += g_injected; g_injected = false; g_readBudget = size_t(1) << 20;
  for (size_t k = 0; k < d.later.size();) if (d.later[k].first <= g_frame) { d.later[k].second(); d.later.erase(d.later.begin() + long(k)); } else ++k;
  if (g_frame % 300 == 0) { logf("Vulkan: frame %llu, %u 3D draws, picture drawn in %u of the last 300 frames, in %s, menu %s", static_cast<unsigned long long>(g_frame), g_lastSceneDraws, shown, g_inScene ? "the scene's image" : "the screen", done ? "drawn" : "not drawn"); shown = 0; }
  if (!done) return d.n.QueuePresentKHR(q, i);
  VkPresentInfoKHR own = *i; own.waitSemaphoreCount = 1; own.pWaitSemaphores = &done; return d.n.QueuePresentKHR(q, &own);
}

// A device from before the game's calls were caught is unknown, and its calls go on to Vulkan itself.
bool isWatched(const void* handle) { Lock l(g_lock); return deviceOf(handle) != nullptr; }
template <typename Function, Function hook> struct Guarded;
template <typename R, typename H, typename... A, R (VKAPI_PTR* hook)(H, A...)> struct Guarded<R (VKAPI_PTR*)(H, A...), hook> {
  static inline R (VKAPI_PTR* real)(H, A...) = nullptr;
  static VKAPI_ATTR R VKAPI_CALL call(H handle, A... a) { return isWatched(handle) ? hook(handle, a...) : real(handle, a...); }
};
struct Guard { PFN_vkVoidFunction call; PFN_vkVoidFunction* real; };
std::unordered_map<std::string, Guard>& guards() { static std::unordered_map<std::string, Guard> all; return all; }

std::unordered_map<std::string, PFN_vkVoidFunction> hooks() {
  std::unordered_map<std::string, PFN_vkVoidFunction> m;
#define RPM_HOOK(name) { m["vk" #name] = reinterpret_cast<PFN_vkVoidFunction>(hook_##name); using G = Guarded<PFN_vk##name, hook_##name>; guards()["vk" #name] = { reinterpret_cast<PFN_vkVoidFunction>(G::call), reinterpret_cast<PFN_vkVoidFunction*>(&G::real) }; }
#define RPM_HOOK2(name, vendor) RPM_HOOK(name) m["vk" #name #vendor] = m["vk" #name]; guards()["vk" #name #vendor] = guards()["vk" #name];
  RPM_HOOK(AllocateMemory) RPM_HOOK(FreeMemory) RPM_HOOK(MapMemory) RPM_HOOK(UnmapMemory) RPM_HOOK(CreateBuffer) RPM_HOOK(DestroyBuffer) RPM_HOOK(BindBufferMemory) RPM_HOOK2(BindBufferMemory2, KHR)
  RPM_HOOK(CreateImage) RPM_HOOK(DestroyImage) RPM_HOOK(CreateImageView) RPM_HOOK(DestroyImageView) RPM_HOOK(CreateSampler) RPM_HOOK(DestroySampler) RPM_HOOK(CreateShaderModule) RPM_HOOK(DestroyShaderModule)
  RPM_HOOK(CreateDescriptorSetLayout) RPM_HOOK(DestroyDescriptorSetLayout) RPM_HOOK(CreatePipelineLayout) RPM_HOOK(DestroyPipelineLayout) RPM_HOOK(AllocateDescriptorSets) RPM_HOOK(UpdateDescriptorSets)
  RPM_HOOK2(CreateDescriptorUpdateTemplate, KHR) RPM_HOOK2(DestroyDescriptorUpdateTemplate, KHR) RPM_HOOK2(UpdateDescriptorSetWithTemplate, KHR)
  RPM_HOOK(CreateRenderPass) RPM_HOOK2(CreateRenderPass2, KHR) RPM_HOOK(DestroyRenderPass) RPM_HOOK(CreateFramebuffer) RPM_HOOK(DestroyFramebuffer) RPM_HOOK(CreateGraphicsPipelines) RPM_HOOK(DestroyPipeline)
  RPM_HOOK(AllocateCommandBuffers) RPM_HOOK(FreeCommandBuffers) RPM_HOOK(BeginCommandBuffer) RPM_HOOK(CmdBindPipeline) RPM_HOOK(CmdBindDescriptorSets) RPM_HOOK(CmdBindVertexBuffers) RPM_HOOK2(CmdBindVertexBuffers2, EXT) RPM_HOOK(CmdBindIndexBuffer) RPM_HOOK(CmdPushConstants)
  RPM_HOOK(CmdSetViewport) RPM_HOOK(CmdSetScissor) RPM_HOOK(CmdSetLineWidth) RPM_HOOK(CmdSetDepthBias) RPM_HOOK(CmdSetBlendConstants) RPM_HOOK(CmdSetDepthBounds) RPM_HOOK(CmdSetStencilCompareMask) RPM_HOOK(CmdSetStencilWriteMask) RPM_HOOK(CmdSetStencilReference)
  RPM_HOOK(CmdBeginRenderPass) RPM_HOOK2(CmdBeginRenderPass2, KHR) RPM_HOOK(CmdNextSubpass) RPM_HOOK2(CmdNextSubpass2, KHR) RPM_HOOK(CmdEndRenderPass) RPM_HOOK2(CmdEndRenderPass2, KHR) RPM_HOOK2(CmdBeginRendering, KHR) RPM_HOOK2(CmdEndRendering, KHR) RPM_HOOK(CmdClearAttachments)
  RPM_HOOK(CmdDraw) RPM_HOOK(CmdDrawIndexed) RPM_HOOK(CmdCopyBuffer) RPM_HOOK2(CmdCopyBuffer2, KHR) RPM_HOOK(CmdUpdateBuffer) RPM_HOOK(CmdCopyBufferToImage) RPM_HOOK2(CmdCopyBufferToImage2, KHR) RPM_HOOK(CmdExecuteCommands)
  RPM_HOOK(GetDeviceQueue) RPM_HOOK(GetDeviceQueue2) RPM_HOOK(QueueSubmit) RPM_HOOK2(QueueSubmit2, KHR) RPM_HOOK(CreateSwapchainKHR) RPM_HOOK(GetSwapchainImagesKHR) RPM_HOOK(DestroySwapchainKHR) RPM_HOOK(QueuePresentKHR)
#undef RPM_HOOK
#undef RPM_HOOK2
  return m;
}
