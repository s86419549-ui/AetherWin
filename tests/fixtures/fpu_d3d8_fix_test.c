#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct FakeComObj {
    void** lpVtbl;
} FakeComObj;

typedef struct D3DPRESENT_PARAMETERS_MIN {
    UINT BackBufferWidth;
    UINT BackBufferHeight;
    DWORD BackBufferFormat;
    UINT BackBufferCount;
    DWORD MultiSampleType;
    DWORD SwapEffect;
    HWND hDeviceWindow;
    BOOL Windowed;
    BOOL EnableAutoDepthStencil;
    DWORD AutoDepthStencilFormat;
    DWORD Flags;
    UINT FullScreen_RefreshRateInHz;
    UINT FullScreen_PresentationInterval;
} D3DPRESENT_PARAMETERS_MIN;

typedef struct D3DLOCKED_RECT_MIN {
    int Pitch;
    void* pBits;
} D3DLOCKED_RECT_MIN;

typedef struct Vertex2DColored {
    float x, y, z, rhw;
    DWORD diffuse;
    float u, v;
} Vertex2DColored;

typedef void* (WINAPI *PFN_Direct3DCreate8)(UINT);
typedef HRESULT (WINAPI *PFN_CreateDevice8)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
typedef HRESULT (WINAPI *PFN_Present8)(void*, const void*, const void*, HWND, const void*);
typedef HRESULT (WINAPI *PFN_CreateTexture8)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CreateImageSurface8)(void*, UINT, UINT, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CopyRects8)(void*, void*, const RECT*, UINT, void*, const POINT*);
typedef HRESULT (WINAPI *PFN_BeginEndScene8)(void*);
typedef HRESULT (WINAPI *PFN_Clear8)(void*, DWORD, const void*, DWORD, DWORD, float, DWORD);
typedef HRESULT (WINAPI *PFN_SetRenderState8)(void*, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_SetTexture8)(void*, DWORD, void*);
typedef HRESULT (WINAPI *PFN_SetTSS8)(void*, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_DrawPrimitiveUP8)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (WINAPI *PFN_SetVertexShader8)(void*, DWORD);

typedef HRESULT (WINAPI *PFN_TexGetSurfaceLevel)(void*, UINT, void**);
typedef HRESULT (WINAPI *PFN_TexLockRect)(void*, UINT, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_TexUnlockRect)(void*, UINT);
typedef HRESULT (WINAPI *PFN_SurfLockRect)(void*, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_SurfUnlockRect)(void*);

#define D3DFMT_A8R8G8B8 21
#define D3DFMT_A4R4G4B4 26
#define D3DFVF_XYZRHW   0x004
#define D3DFVF_DIFFUSE  0x040
#define D3DFVF_TEX1     0x100
#define D3DPT_TRIANGLELIST  4
#define D3DPT_TRIANGLESTRIP 5

static uint32_t FloatBits(float v) {
    uint32_t b = 0;
    memcpy(&b, &v, sizeof(b));
    return b;
}

static uint16_t ReadFcw(void) {
    uint16_t cw = 0;
#ifdef _MSC_VER
    __asm {
        fnstcw cw
    }
#else
    __asm__ __volatile__("fnstcw %0" : "=m"(cw));
#endif
    return cw;
}

static void WriteFcw(uint16_t cw) {
#ifdef _MSC_VER
    __asm {
        fldcw cw
    }
#else
    __asm__ __volatile__("fldcw %0" : : "m"(cw));
#endif
}

int main(void) {
    /* 1. Verify initial x87 FCW has all 6 exception bits masked (0x3F) */
    uint16_t init_cw = ReadFcw();
    if ((init_cw & 0x3FU) != 0x3FU) {
        printf("FAIL: initial FCW=0x%04X unmasked exceptions!\n", init_cw);
        return 1;
    }

    /* Run CRT transcendental math loop (inexact results must NOT trigger 0xC000008F) */
    volatile double sum = 0.0;
    for (int i = 1; i <= 200; ++i) {
        double a = (double)i * 0.017453292519943295;
        sum += sin(a) * cos(a) + atan2(sin(a), cos(a)) + sqrt((double)i * 1.37) + pow(1.03, (double)(i % 20));
    }
    if (!(sum > 100.0)) {
        printf("FAIL: math sum invalid: %f\n", (double)sum);
        return 2;
    }

    /* 2. Verify CreateDevice without D3DCREATE_FPU_PRESERVE restores masked FCW */
    HMODULE d3d8_mod = LoadLibraryA("d3d8.dll");
    if (!d3d8_mod) return 3;
    PFN_Direct3DCreate8 pCreate8 = (PFN_Direct3DCreate8)GetProcAddress(d3d8_mod, "Direct3DCreate8");
    FakeComObj* d3d8 = (FakeComObj*)pCreate8(220);
    if (!d3d8) return 4;

    /* Deliberately clear precision mask bit 5 before CreateDevice */
    WriteFcw((uint16_t)(init_cw & ~0x0020U));

    D3DPRESENT_PARAMETERS_MIN pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.Windowed = TRUE;
    pp.SwapEffect = 1;

    FakeComObj* dev = NULL;
    PFN_CreateDevice8 fnCreateDev = (PFN_CreateDevice8)(d3d8->lpVtbl[15]);
    if (fnCreateDev(d3d8, 0, 1, NULL, 0x20 /* SOFTWARE_VERTEXPROCESSING, no FPU_PRESERVE */, &pp, (void**)&dev) != 0 || !dev) {
        printf("FAIL: CreateDevice\n");
        return 5;
    }

    uint16_t post_cw = ReadFcw();
    if ((post_cw & 0x3FU) != 0x3FU) {
        printf("FAIL: post-CreateDevice FCW=0x%04X unmasked!\n", post_cw);
        return 6;
    }

    /* Post-CreateDevice math loop */
    for (int i = 1; i <= 100; ++i) {
        sum += sin((double)i * 0.1234567) + cos((double)i * 0.7654321);
    }

    /* 3. Create 512x256 D3DFMT_A4R4G4B4 (fmt=26) texture, verify Pitch==1024 */
    PFN_CreateTexture8 fnCreateTex = (PFN_CreateTexture8)(dev->lpVtbl[20]);
    FakeComObj* tex_a4 = NULL;
    if (fnCreateTex(dev, 512, 256, 1, 0, D3DFMT_A4R4G4B4, 1, (void**)&tex_a4) != 0 || !tex_a4) {
        return 7;
    }
    D3DLOCKED_RECT_MIN lr;
    PFN_TexLockRect fnTexLock = (PFN_TexLockRect)(tex_a4->lpVtbl[16]);
    PFN_TexUnlockRect fnTexUnlock = (PFN_TexUnlockRect)(tex_a4->lpVtbl[17]);
    if (fnTexLock(tex_a4, 0, &lr, NULL, 0) != 0 || !lr.pBits) return 8;
    if (lr.Pitch != 1024) {
        printf("FAIL: A4R4G4B4 512w pitch=%d expected 1024\n", lr.Pitch);
        return 9;
    }
    uint16_t* row0 = (uint16_t*)lr.pBits;
    row0[0] = 0xF0F0; /* A=F(255), R=0(0), G=F(255), B=0(0) */
    row0[1] = 0x8F0F; /* A=8(136), R=F(255), G=0(0), B=F(255) */
    row0[2] = 0xFFFF; /* A=F(255), R=F(255), G=F(255), B=F(255) */
    row0[3] = 0x408C; /* A=4(68), R=0(0), G=8(136), B=C(204) */
    fnTexUnlock(tex_a4, 0);

    /* 4. CopyRects(ImageSurface A8R8G8B8 -> TextureSurface A4R4G4B4) followed by Tex::LockRect alpha patch */
    PFN_CreateImageSurface8 fnCreateImg = (PFN_CreateImageSurface8)(dev->lpVtbl[27]);
    FakeComObj* img = NULL;
    if (fnCreateImg(dev, 4, 4, D3DFMT_A8R8G8B8, (void**)&img) != 0 || !img) return 10;
    if (((PFN_SurfLockRect)img->lpVtbl[9])(img, &lr, NULL, 0) != 0) return 11;
    for (int y = 0; y < 4; ++y) {
        DWORD* p = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < 4; ++x) {
            p[x] = 0xFFAA5500U; /* A=FF, R=AA(0xA*17=170), G=55(0x5*17=85), B=00 */
        }
    }
    ((PFN_SurfUnlockRect)img->lpVtbl[10])(img);

    FakeComObj* tex_patched = NULL;
    if (fnCreateTex(dev, 4, 4, 1, 0, D3DFMT_A4R4G4B4, 1, (void**)&tex_patched) != 0 || !tex_patched) return 12;
    FakeComObj* tex_surf = NULL;
    if (((PFN_TexGetSurfaceLevel)tex_patched->lpVtbl[15])(tex_patched, 0, (void**)&tex_surf) != 0 || !tex_surf) return 13;

    PFN_CopyRects8 fnCopyRects = (PFN_CopyRects8)(dev->lpVtbl[28]);
    if (fnCopyRects(dev, img, NULL, 0, tex_surf, NULL) != 0) return 14;

    /* Now LockRect the texture and patch only the alpha nibble (preserve RGB!) */
    if (fnTexLock(tex_patched, 0, &lr, NULL, 0) != 0 || !lr.pBits) return 15;
    uint16_t* p0 = (uint16_t*)lr.pBits;
    p0[0] = (uint16_t)((p0[0] & 0x0FFFU) | 0x8000U); /* A becomes 0x8(136), RGB stays A,5,0 -> 170,85,0 */
    fnTexUnlock(tex_patched, 0);

    /* 5. Submit XYZRHW | DIFFUSE | TEX1 draw call with Fog / AlphaFunc / TextureFactor / TSS */
    PFN_Clear8 fnClear = (PFN_Clear8)(dev->lpVtbl[36]);
    PFN_BeginEndScene8 fnBegin = (PFN_BeginEndScene8)(dev->lpVtbl[34]);
    PFN_BeginEndScene8 fnEnd = (PFN_BeginEndScene8)(dev->lpVtbl[35]);
    PFN_SetRenderState8 fnSetRS = (PFN_SetRenderState8)(dev->lpVtbl[50]);
    PFN_SetTexture8 fnSetTex = (PFN_SetTexture8)(dev->lpVtbl[61]);
    PFN_SetTSS8 fnSetTSS = (PFN_SetTSS8)(dev->lpVtbl[63]);
    PFN_SetVertexShader8 fnSetVS = (PFN_SetVertexShader8)(dev->lpVtbl[76]);
    PFN_DrawPrimitiveUP8 fnDrawUP = (PFN_DrawPrimitiveUP8)(dev->lpVtbl[72]);
    PFN_Present8 fnPresent = (PFN_Present8)(dev->lpVtbl[15]);

    fnClear(dev, 0, NULL, 3, 0xFF000000U, 1.0f, 0);
    fnBegin(dev);
    fnSetVS(dev, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    fnSetTex(dev, 0, tex_a4);
    fnSetRS(dev, 28 /* FOGENABLE */, 1);
    fnSetRS(dev, 36 /* FOGSTART */, FloatBits(500.0f));
    fnSetRS(dev, 37 /* FOGEND */, FloatBits(2000.0f));
    fnSetRS(dev, 15 /* ALPHATESTENABLE */, 1);
    fnSetRS(dev, 24 /* ALPHAREF */, 4);
    fnSetRS(dev, 25 /* ALPHAFUNC */, 6 /* D3DCMP_NOTEQUAL */);
    fnSetRS(dev, 60 /* TEXTUREFACTOR */, 0x80C0E0FFU);
    fnSetTSS(dev, 0, 1 /* COLOROP */, 4 /* MODULATE */);
    fnSetTSS(dev, 0, 3 /* COLORARG2 */, 3 /* D3DTA_TFACTOR */);
    fnSetTSS(dev, 0, 13 /* ADDRESSU */, 1 /* WRAP */);
    fnSetTSS(dev, 0, 14 /* ADDRESSV */, 3 /* CLAMP */);

    Vertex2DColored quad[4] = {
        {100.0f, 120.0f, 0.5f, 1.0f, 0xFF4080C0U, 0.25f, 0.50f},
        {300.0f, 120.0f, 0.5f, 1.0f, 0xFF4080C0U, 0.75f, 0.50f},
        {100.0f, 240.0f, 0.5f, 1.0f, 0xFF4080C0U, 0.25f, 1.00f},
        {300.0f, 240.0f, 0.5f, 1.0f, 0xFF4080C0U, 0.75f, 1.00f},
    };
    fnDrawUP(dev, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex2DColored));

    fnSetTex(dev, 0, tex_patched);
    fnDrawUP(dev, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex2DColored));

    fnEnd(dev);
    fnPresent(dev, NULL, NULL, NULL, NULL);

    /* 6. Verify RaiseException log deduplication (non-FP code 0x12345678 x5) */
    for (int i = 0; i < 5; ++i) {
        RaiseException(0x12345678U, 0, 0, NULL);
    }

    printf("FPU_D3D8_FIX_OK fcw_init=0x%04X fcw_post=0x%04X\n", init_cw, post_cw);
    fflush(stdout);
    ExitProcess(0);
    return 0;
}
