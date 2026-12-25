// Puts the sky behind the traced picture, and the clouds and the air in front of it. The result replaces the base image, so the
// compose pass does not add the light again.
//
// The two haze renderers are separate variants, because a phone's driver needs long for a shader that holds both.
//
//!variant sky_composite.comp
//!> HAZE_V3=0
//!variant sky_composite_v3.comp
//!> HAZE_V3=1
//!end-variants
#include "sky_host.slangh"

layout(binding = SKY_CAMERA)              ConstantBuffer<Camera> camera;
layout(binding = SKY_NEAR_SCATTER)        Texture3D<float4> apNearScatter;
layout(binding = SKY_FAR_SCATTER)         Texture3D<float4> apFarScatter;
layout(binding = SKY_FAR_TRANSMITTANCE)   Texture3D<float4> apFarTransmittance;
layout(binding = SKY_FROXEL_AUX)          Texture3D<float4> apFroxelAux;
layout(binding = SKY_LIGHTS)              StructuredBuffer<AerialPerspectiveLight> apLights;
layout(binding = SKY_LIGHT_CLUSTERS)      StructuredBuffer<uint> apLightClusters;
layout(binding = SKY_TILE_DEPTH)          Texture2D<float> apTileDepth;
layout(binding = SKY_LINEAR_SAMPLER)      SamplerState apSampler;
layout(binding = SKY_CLOUD_RENDER)        Texture2D<float4> cloudRender;
layout(binding = SKY_CLOUD_DEPTH)         Texture2D<float4> cloudDepth;
layout(binding = SKY_HAZE_REFERENCE)      Texture2D<float4> hazeReference;
layout(binding = SKY_HAZE_FAR_SUN)        Texture3D<float4> hazeFarSun;
layout(binding = SKY_HAZE_SHAPING_ATLAS)  Texture2DArray<float4> hazeShapingAtlas;
layout(binding = SKY_HAZE_SHAPING_SAMPLER) SamplerState hazeShapingSampler;
layout(binding = SKY_LINEAR_VIEW_Z)       Texture2D<float> linearViewZ;
layout(binding = SKY_LIGHT_PING, rgba16f) RWTexture2D<float4> lightPing;
layout(binding = SKY_LIGHT_PONG, rgba16f) RWTexture2D<float4> lightPong;
layout(binding = SKY_ALBEDO, rgba8)       RWTexture2D<float4> albedoImage;
layout(binding = SKY_BASE, rgba16f)       RWTexture2D<float4> base;

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint2 pixel : SV_DispatchThreadID)
{
  if (pixel.x >= cb.width || pixel.y >= cb.height)
  {
    return;
  }
  AtmosphereArgs args = atmosphereArgs;
#if !HAZE_V3
  args.apHazeMode = 0u;  // Known when compiling, so the other renderer's code drops out of the cloud composite too.
#endif
  const CameraDirections ray = cameraScreenUVToDirection(camera, cameraPixelCoordinateToScreenUV(camera, ivec2(pixel)), false);
  const float viewZ = linearViewZ[pixel];
  const bool miss = viewZ >= cb.missLinearViewZ;
  const vec4 albedo = albedoImage[pixel];
  const vec3 traced = base[pixel].rgb;
  const float viewDistance = miss ? 0.0f : viewZ / max(abs(ray.viewDirection.z), 1e-6f);

  vec3 radiance;
  if (miss)
  {
    radiance = evalSkyRadiance(ray.worldDirection, args, pixel, cb.frameIndex, cb.zUp != 0u, /*isPrimaryRay=*/true,
                               /*applySkyIndirectRadianceScale=*/false, NUMOS_SKY_DISKS_ALL);
  }
  else
  {
    radiance = (cb.lightInPong != 0u ? lightPong[pixel].rgb : lightPing[pixel].rgb) * albedo.rgb * albedo.rgb + traced;
  }

  vec3 alphaBlend = vec3(0.0f);
  vec3 foreground = vec3(0.0f);
  vec4 cloudOverPixel;
  numosApplyCloudComposite(camera, args, cloudRender, cloudDepth, apFarScatter, apFarTransmittance, apSampler, pixel, miss, viewDistance,
                           1.0f, vec3(1.0f), radiance, alphaBlend, false, 0.0f, foreground, 0.0f, false, cloudOverPixel);
#if HAZE_V3
  vec3 airInScatter;
  vec3 airTransmittance;
  vec3 nearInScatter;
  numosApplyHaze(camera, args, false, apNearScatter, hazeReference, args.apHazeMode == 2u, apFarScatter, apFarTransmittance, hazeFarSun,
                 apFroxelAux, apSampler, apLights, apLightClusters, hazeShapingAtlas, hazeShapingSampler, pixel, miss, viewDistance,
                 vec3(1.0f), vec3(1.0f), cloudOverPixel, radiance, airInScatter, airTransmittance, nearInScatter);
#else
  numosApplyAerialPerspective(camera, args, false, apNearScatter, apTileDepth, apFarScatter, apFarTransmittance, apFroxelAux, apLights,
                              apLightClusters, apSampler, pixel, miss, viewDistance, vec3(1.0f), vec3(1.0f), cloudOverPixel, radiance);
#endif

  // Where nothing was hit, the base image holds the see-through things in front of the sky, and the albedo's fourth channel how much of
  // the sky they let through.
  if (miss)
  {
    radiance = traced + radiance * albedo.a;
  }
  base[pixel] = vec4(all(isfinite(radiance)) ? clamp(radiance, vec3(0.0f), vec3(60000.0f)) : vec3(0.0f), miss ? 0.0f : 1.0f);
}
