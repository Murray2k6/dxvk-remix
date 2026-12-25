// Turns the path tracer's normal image into the depth image that NUMOS reads. The normal's fourth channel is the distance along the
// camera's forward axis, and 0 where the ray hit nothing.
#include "sky_shared.h"

layout(binding = SKY_ARGS)             ConstantBuffer<SkyArgs> cb;
layout(binding = SKY_NORMAL, rgba16f)  RWTexture2D<float4> normalImage;
layout(binding = SKY_LINEAR_VIEW_Z, r32f) RWTexture2D<float> linearViewZ;

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
  if (pixel.x >= cb.width || pixel.y >= cb.height)
  {
    return;
  }
  const float z = normalImage[pixel].w;
  linearViewZ[pixel] = z > 0.0f ? z : cb.missLinearViewZ;
}
