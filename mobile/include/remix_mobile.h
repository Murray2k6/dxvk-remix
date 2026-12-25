/*
 * Remix Plus Mobile: the Remix Plus C API (remix/remix_c.h, unmodified) on Android and Linux.
 *
 * Include this header instead of remix_c.h. It supplies the few Windows words that remix_c.h
 * needs, pulls the header in, and adds the mobile-only exports.
 *
 * Differences from Windows that a host can notice:
 *   - remixapi_Path is const wchar_t*, and wchar_t is 4 bytes here, 2 bytes on Windows.
 *   - remixapi_StartupInfo::hwnd is ignored. The frame is read with remixapi_mobile_GetFrame.
 */
#ifndef REMIX_MOBILE_H_
#define REMIX_MOBILE_H_

#include <stddef.h>
#include <stdint.h>

#ifndef _WIN32
  #ifndef __stdcall
    #define __stdcall
    #define REMIX_MOBILE_UNDEF_STDCALL
  #endif
  #ifndef __declspec
    #define __declspec(x) __attribute__((visibility("default")))
    #define REMIX_MOBILE_UNDEF_DECLSPEC
  #endif
  #define REMIX_WINAPI_NO_INCLUDE
  #define REMIX_WINAPI_NO_LIBRARY_LOADER
  #define REMIX_ALLOW_X86
#endif

#include "remix/remix_c.h"

#define REMIXAPI_MOBILE_VERSION 1u
#define REMIX_MOBILE_API __attribute__((visibility("default")))

#ifdef __cplusplus
extern "C" {
#endif

/* What the GPU can do. Fill structSize before the call. Valid before Startup. */
/* GetCaps and GetStats also accept the structSize of an older header, and then leave the newer fields out. */
typedef struct remixapi_MobileCaps {
  uint32_t structSize;
  uint32_t mobileVersion;        /* REMIXAPI_MOBILE_VERSION of the library */
  uint32_t vulkanApiVersion;     /* VkPhysicalDeviceProperties::apiVersion */
  uint32_t vendorId;
  uint32_t deviceId;
  remixapi_Bool supported;       /* 1 when Startup can succeed */
  uint32_t maxTextures;          /* textures that can be live at once */
  char     deviceName[256];
  char     missing[256];         /* why supported is 0, or which ray tracing feature the software tracer stands in for */
  remixapi_Bool rayTracingHardware; /* 0: rays are traced in compute shaders, which is slower */
} remixapi_MobileCaps;

/* The newest finished frame: RGBA8, sRGB-encoded, top row first. Valid until the next Present or Shutdown. */
typedef struct remixapi_MobileFrame {
  uint32_t    structSize;
  uint32_t    width;
  uint32_t    height;
  uint32_t    rowPitch;          /* bytes */
  uint64_t    frameIndex;        /* 0 = no frame finished yet, pixels is null */
  const void* pixels;
} remixapi_MobileFrame;

typedef struct remixapi_MobileStats {
  uint32_t structSize;
  uint32_t instances;            /* traced in the newest submitted frame */
  uint32_t surfaces;
  uint32_t meshes;               /* live */
  uint32_t materials;
  uint32_t textures;
  uint32_t lights;
  uint32_t pendingBlasBuilds;    /* meshes that wait for a later frame's build budget */
  uint64_t deviceMemoryBytes;
  float    gpuMilliseconds;      /* newest finished frame, 0 without timestamps */
  float    cpuMilliseconds;      /* time inside the last Present, the wait for the GPU included */
  uint32_t rayTracingHardware;   /* 0: rays are traced in compute shaders */
  uint32_t skyState;             /* the Numos sky. 0 off, 1 preparing its shaders, 2 drawing, 3 not possible on this GPU */
  uint32_t skyShadersDone;       /* while preparing */
  uint32_t skyShaders;
  uint32_t tracedWidth, tracedHeight; /* the size that rays are traced at now; mobile.autoResolution can lower it */
  char     skyProblem[160];      /* why skyState is 3, otherwise empty */
} remixapi_MobileStats;

/* The scene that Capture saves as USD, in the layout of the desktop's captures. */
typedef struct remixapi_MobileCapture {
  uint32_t structSize;
  uint32_t state;                /* 0 none yet, 1 at work, 2 saved, 3 failed */
  uint32_t meshes, materials, textures, instances;
  char     folder[512];
  char     text[512];            /* the file's name, or why it failed */
} remixapi_MobileCapture;

/* The Remix mods that were found, in <folder>/rtx-remix/mods/<name>/mod.usda (or .usd, .usdc). */
typedef struct remixapi_MobileMods {
  uint32_t structSize;
  uint32_t loading;
  uint32_t mods, materials, meshes, textures; /* what they replace, and how many of their textures are loaded */
  uint32_t problems;             /* files that are missing or cannot be read */
  char     names[256];
  char     firstProblem[512];
} remixapi_MobileMods;

typedef remixapi_ErrorCode (REMIXAPI_PTR* PFN_remixapi_mobile_GetCaps)(remixapi_MobileCaps* out_caps);
typedef remixapi_ErrorCode (REMIXAPI_PTR* PFN_remixapi_mobile_SetOutputSize)(uint32_t width, uint32_t height);
typedef remixapi_ErrorCode (REMIXAPI_PTR* PFN_remixapi_mobile_GetFrame)(remixapi_MobileFrame* out_frame);
typedef remixapi_ErrorCode (REMIXAPI_PTR* PFN_remixapi_mobile_GetStats)(remixapi_MobileStats* out_stats);

REMIX_MOBILE_API remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetCaps(remixapi_MobileCaps* out_caps);
/* Output size in pixels, before rtx.resolutionScale. Default 1280x720. Any thread; applies on the next Present. */
REMIX_MOBILE_API remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_SetOutputSize(uint32_t width, uint32_t height);
REMIX_MOBILE_API remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetFrame(remixapi_MobileFrame* out_frame);
REMIX_MOBILE_API remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetStats(remixapi_MobileStats* out_stats);
/* Saves the next frame's scene to <first folder of mobile.dataFolders>/rtx-remix/captures. GetCapture tells how it went. */
REMIX_MOBILE_API remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_Capture(void);
REMIX_MOBILE_API remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetCapture(remixapi_MobileCapture* out_capture);
REMIX_MOBILE_API remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetMods(remixapi_MobileMods* out_mods);
/* Hands a touch to the wrapper's menu. action: 0 down, 1 up, 2 move, 3 cancel, as in MotionEvent. x and y: 0..1 across the
   picture from its top left. The wrapper reads Android's touches itself, so this is for tests and unusual hosts. Any thread. */
REMIX_MOBILE_API remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_MenuTouch(uint32_t action, float x, float y);

#ifdef __cplusplus
}
#endif

#endif /* REMIX_MOBILE_H_ */
