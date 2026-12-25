// The sky in every direction, clouds included, as an octahedral map. The path tracer reads it for rays that leave the scene.
// The sun and the moons are lights of their own and are left out, so that they are not counted twice.
#include "sky_host.slangh"

layout(binding = SKY_OUT_ENVIRONMENT, rgba16f) RWTexture2D<float4> environment;

vec3 octahedralDirection(vec2 uv)
{
  const vec2 p = uv * 2.0f - 1.0f;
  vec3 d = vec3(p.x, p.y, 1.0f - abs(p.x) - abs(p.y));
  if (d.z < 0.0f)
  {
    d.xy = (1.0f - abs(d.yx)) * vec2(d.x >= 0.0f ? 1.0f : -1.0f, d.y >= 0.0f ? 1.0f : -1.0f);
  }
  return normalize(d);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
  uint2 size;
  environment.GetDimensions(size.x, size.y);
  if (pixel.x >= size.x || pixel.y >= size.y)
  {
    return;
  }
  const vec3 direction = octahedralDirection((vec2(pixel) + 0.5f) / vec2(size));
  const vec3 radiance = evalSkyRadiance(direction, atmosphereArgs, pixel, cb.frameIndex, cb.zUp != 0u, /*isPrimaryRay=*/false,
                                        /*applySkyIndirectRadianceScale=*/true, NUMOS_SKY_DISKS_NONE);
  environment[pixel] = vec4(all(isfinite(radiance)) ? max(radiance, vec3(0.0f)) : vec3(0.0f), 1.0f);
}
