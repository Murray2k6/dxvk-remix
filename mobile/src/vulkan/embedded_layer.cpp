// Carries the Vulkan layer inside the main library, after a marker and its size. The app takes it out when it patches a game, so the two
// always belong together. Patcher.java looks for the same marker.
__asm__(
  ".section .rodata\n"
  ".balign 8\n"
  ".globl remixVulkanLayer\n"
  ".hidden remixVulkanLayer\n"
  "remixVulkanLayer:\n"
  ".ascii \"REMIXPLUS-VULKAN-LAYER:\"\n"
  ".byte 0\n"
  ".4byte 2f - 1f\n"
  "1:\n"
  ".incbin \"" REMIX_MOBILE_VULKAN_LAYER "\"\n"
  "2:\n"
  ".previous\n");

extern "C" const unsigned char remixVulkanLayer[];

// Keeps the linker from dropping it.
extern "C" __attribute__((visibility("default"))) const void* remixMobileVulkanLayer() {
  return remixVulkanLayer;
}
