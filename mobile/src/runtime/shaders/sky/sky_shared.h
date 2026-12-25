// Layout shared by numos_sky.cpp and the sky passes (scalar layout).
#pragma once

#include "numos/util/shader_types.h"

NUMOS_SHARED_BEGIN

struct SkyArgs {
  // Towards the light. The cloud shadows of the sun and of the brightest moon are baked for these directions.
  vec3  toSun;
  float missLinearViewZ;
  vec3  toMoon;
  float shadowHalfExtent;  // world units around the camera that the baked cloud shadow covers
  vec3  cameraPosition;
  uint  zUp;
  uint  frameIndex;
  uint  width;
  uint  height;
  uint  lightInPong;       // the noise filter's result is in the pong image
};

NUMOS_SHARED_END

#define SKY_TRANSMITTANCE_LUT       0
#define SKY_MULTISCATTERING_LUT     1
#define SKY_VIEW_LUT                2
#define SKY_VIEW_SAMPLER            3
#define SKY_CLOUD_TRANSMITTANCE     4
#define SKY_CLOUD_SHADOW_MAP        5
#define SKY_CLOUD_NOISE_SAMPLER     6
#define SKY_CLOUD_SECONDARY_LUT     7
#define SKY_STAR_CELLS              8
#define SKY_STARS                   9
#define SKY_MILKY_WAY               10
#define SKY_STARLIGHT_LOW           11
#define SKY_MOON                    12
#define SKY_ARGS                    13
#define SKY_CAMERA                  14
#define SKY_ATMOSPHERE_ARGS         15
#define SKY_NEAR_SCATTER            16
#define SKY_FAR_SCATTER             17
#define SKY_FAR_TRANSMITTANCE       18
#define SKY_FROXEL_AUX              19
#define SKY_LIGHTS                  20
#define SKY_LIGHT_CLUSTERS          21
#define SKY_TILE_DEPTH              22
#define SKY_LINEAR_SAMPLER          23
#define SKY_CLOUD_RENDER            24
#define SKY_CLOUD_DEPTH             25
#define SKY_HAZE_REFERENCE          26
#define SKY_HAZE_FAR_SUN            27
#define SKY_HAZE_SHAPING_ATLAS      28
#define SKY_HAZE_SHAPING_SAMPLER    29
#define SKY_LINEAR_VIEW_Z           30
#define SKY_OUT_ENVIRONMENT         31
#define SKY_OUT_SHADOW              32
#define SKY_LIGHT_PING              33
#define SKY_LIGHT_PONG              34
#define SKY_ALBEDO                  35
#define SKY_BASE                    36
#define SKY_NORMAL                  37
#define SKY_BLUE_NOISE              38
