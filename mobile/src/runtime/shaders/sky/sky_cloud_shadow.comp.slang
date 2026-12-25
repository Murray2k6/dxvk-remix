// How much of the sun (red) and of the brightest moon (green) the clouds let through, on the horizontal plane at the camera's height.
// The light is parallel, so any point finds its shadow by following the light to this plane.
#include "sky_host.slangh"

layout(binding = SKY_OUT_SHADOW, rgba16f) RWTexture2D<float4> shadow;

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
  uint2 size;
  shadow.GetDimensions(size.x, size.y);
  if (pixel.x >= size.x || pixel.y >= size.y)
  {
    return;
  }
  const vec2 offset = ((vec2(pixel) + 0.5f) / vec2(size) * 2.0f - 1.0f) * cb.shadowHalfExtent;
  const bool zUp = cb.zUp != 0u;
  const vec3 position = cb.cameraPosition + (zUp ? vec3(offset.x, offset.y, 0.0f) : vec3(offset.x, 0.0f, offset.y));
  vec2 through = vec2(1.0f);
  if (atmosphereArgs.cloudVoxelShadowsEnable != 0u)
  {
    through.x = sampleCloudGroundShadow_OptionB(position, cb.toSun, atmosphereArgs, zUp);
    through.y = sampleCloudGroundShadow_OptionB(position, cb.toMoon, atmosphereArgs, zUp);
  }
  shadow[pixel] = vec4(through, 0.0f, 0.0f);
}
