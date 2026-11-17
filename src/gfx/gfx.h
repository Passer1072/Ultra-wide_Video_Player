/* Direct3D 11 graphics layer (C API via COBJMACROS). */
#ifndef UW_GFX_H
#define UW_GFX_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include "../base/base.h"

#define UW_SAFE_RELEASE(p) do { if (p) { IUnknown_Release((IUnknown *)(p)); (p) = NULL; } } while (0)

typedef enum GfxPixelShader {
    GFX_PS_TEX,          /* premultiplied RGBA texture * tint alpha            */
    GFX_PS_YUV,          /* two-plane YUV (NV12/P010) -> RGB, feather mask      */
    GFX_PS_SOLID,        /* solid / linear gradient                            */
    GFX_PS_BLUR_DOWN,    /* dual-kawase downsample                              */
    GFX_PS_BLUR_UP,      /* dual-kawase upsample                                */
    GFX_PS_FILL,         /* blurred background grade (brightness/sat/vignette) */
    GFX_PS_PRESENT,      /* canvas -> 8-bit output with dithering               */
    GFX_PS_SHADOW,       /* soft rectangular drop shadow                        */
    GFX_PS_FX,           /* procedural wall effects                             */
    GFX_PS_AMBIENT,      /* ambient light extension                             */
    GFX_PS_WARP,         /* canvas -> output with corner correction             */
    GFX_PS_XFADE,        /* whole-screen transition between two canvases        */
    GFX_PS_COUNT
} GfxPixelShader;

typedef enum GfxBlend {
    GFX_BLEND_OPAQUE,
    GFX_BLEND_PREMUL,     /* premultiplied alpha over */
    GFX_BLEND_ADD,
    GFX_BLEND_SCREEN,
    GFX_BLEND_MULTIPLY,
    GFX_BLEND_COUNT
} GfxBlend;

typedef enum GfxSampler {
    GFX_SAMP_LINEAR_CLAMP,
    GFX_SAMP_POINT_CLAMP,
    GFX_SAMP_LINEAR_WRAP,
    GFX_SAMP_LINEAR_MIRROR,
    GFX_SAMP_TRILINEAR_CLAMP,
    GFX_SAMP_COUNT
} GfxSampler;

/* Must match cbuffer Params in shaders/common.hlsli (16-byte rows). */
typedef struct GfxParams {
    f32 dst[4];      /* NDC rect: x0, y0(top), x1, y1(bottom) */
    f32 src[4];      /* UV rect:  u0, v0, u1, v1              */
    f32 color[4];
    f32 color2[4];
    f32 p[4][4];     /* shader specific                       */
    f32 yuv[3][4];   /* YUV->RGB rows (dot with y,cb,cr,1)     */
    f32 texel[4];    /* 1/w, 1/h, w, h of the *destination*    */
} GfxParams;

typedef struct GfxTarget {
    ID3D11Texture2D          *tex;
    ID3D11RenderTargetView   *rtv;
    ID3D11ShaderResourceView *srv;
    int w, h, mips;
    DXGI_FORMAT fmt;
} GfxTarget;

typedef struct GfxTexture {
    ID3D11Texture2D          *tex;
    ID3D11ShaderResourceView *srv;
    int w, h;
} GfxTexture;

typedef struct GfxSwapchain {
    IDXGISwapChain1        *sc;
    ID3D11RenderTargetView *rtv;
    HWND hwnd;
    int  w, h;
    bool tearing;
    HANDLE waitable;
    /* GDI present: used when the window's monitor is driven by another adapter (remote desktop, virtual or
     * software displays). DXGI's cross-adapter present is extremely slow there (~180 ms per frame). */
    bool gdi;
    ID3D11Texture2D *gdi_tex, *gdi_staging;
    f64  gdi_last;
} GfxSwapchain;

typedef struct GfxDevice {
    ID3D11Device        *dev;
    ID3D11DeviceContext *ctx;
    IDXGIFactory2       *factory;
    D3D_FEATURE_LEVEL    level;
    char                 adapter_name[128];
    bool                 tearing_supported;

    ID3D11VertexShader  *vs_quad;
    ID3D11PixelShader   *ps[GFX_PS_COUNT];
    ID3D11BlendState    *blend[GFX_BLEND_COUNT];
    ID3D11SamplerState  *samp[GFX_SAMP_COUNT];
    ID3D11RasterizerState *rs_default, *rs_scissor;
    ID3D11Buffer        *cb;

    /* current target size, used by gfx_params_rect */
    int target_w, target_h;
} GfxDevice;

extern GfxDevice *g_gfx;

bool gfx_init(bool debug_layer);
void gfx_shutdown(void);

/* Render targets & textures */
bool gfx_target_create(GfxTarget *t, int w, int h, DXGI_FORMAT fmt, bool mips);
void gfx_target_release(GfxTarget *t);
bool gfx_target_ensure(GfxTarget *t, int w, int h, DXGI_FORMAT fmt, bool mips);   /* (re)create if size differs */
bool gfx_texture_create_rgba8(GfxTexture *t, int w, int h, const void *rgba, int stride, bool dynamic);
bool gfx_texture_create_r8(GfxTexture *t, int w, int h, const void *data, int stride);
void gfx_texture_update(GfxTexture *t, int x, int y, int w, int h, const void *data, int stride);
void gfx_texture_release(GfxTexture *t);

/* Swapchain (flip model) */
bool gfx_swapchain_create(GfxSwapchain *s, HWND hwnd, int w, int h);
bool gfx_swapchain_resize(GfxSwapchain *s, int w, int h);
void gfx_swapchain_present(GfxSwapchain *s, bool vsync);
void gfx_swapchain_release(GfxSwapchain *s);

/* Drawing */
void gfx_bind_target(ID3D11RenderTargetView *rtv, int w, int h);
void gfx_bind_gfx_target(GfxTarget *t);
void gfx_clear(ID3D11RenderTargetView *rtv, UwColor c);
/* Non-blocking GPU timer (timestamp queries); results arrive a few frames later. */
#define GFX_TIMER_RING 4
typedef struct GfxTimer {
    ID3D11Query *dj[GFX_TIMER_RING], *a[GFX_TIMER_RING], *b[GFX_TIMER_RING];
    bool busy[GFX_TIMER_RING];
    int  head, active;
    f64  ms;                   /* latest result, < 0 until the first one arrives */
} GfxTimer;
void gfx_timer_begin(GfxTimer *t);
void gfx_timer_end(GfxTimer *t);
f64  gfx_timer_poll(GfxTimer *t);
void gfx_timer_release(GfxTimer *t);
/* Dedicated video memory in use by this process (MB), -1 if unknown. */
f64  gfx_gpu_memory_mb(void);
void gfx_finish(void);   /* flush and wait until the GPU is idle (timing / diagnostics) */
void gfx_set_scissor(int x, int y, int w, int h);   /* w<=0 disables */

/* Fill dst rect (pixels, in the current target) and the default full UV. */
void gfx_params_init(GfxParams *p);
void gfx_params_rect(GfxParams *p, f32 x, f32 y, f32 w, f32 h);
void gfx_params_uv(GfxParams *p, f32 u0, f32 v0, f32 u1, f32 v1);
void gfx_params_color(GfxParams *p, UwColor c);

/* the same quad with a pixel shader of the caller's (custom effects) */
void gfx_draw_custom(ID3D11PixelShader *ps, GfxBlend blend, GfxSampler samp,
                     ID3D11ShaderResourceView *const *srvs, int nsrv, const GfxParams *p);
void gfx_draw(GfxPixelShader ps, GfxBlend blend, GfxSampler samp,
              ID3D11ShaderResourceView *const *srvs, int nsrv, const GfxParams *p);

/* Read back an RGBA8 target into tightly packed memory (w*h*4). */
bool gfx_readback_rgba8(GfxTarget *t, u8 *out);

#endif
