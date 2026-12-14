#define WIN32_LEAN_AND_MEAN
#include <windows.h>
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

typedef struct VtxNoDiffuse {
    float x, y, z, rhw;
    float u, v;
} VtxNoDiffuse;

typedef void* (WINAPI *PFN_Direct3DCreate8)(UINT);
typedef HRESULT (WINAPI *PFN_CreateDevice8)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
typedef HRESULT (WINAPI *PFN_ResourceManagerDiscardBytes)(void*, DWORD);
typedef HRESULT (WINAPI *PFN_Present8)(void*, const void*, const void*, HWND, const void*);
typedef HRESULT (WINAPI *PFN_GetBackBuffer8)(void*, UINT, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CreateTexture8)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CreateVB8)(void*, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CreateRenderTarget8)(void*, UINT, UINT, DWORD, DWORD, BOOL, void**);
typedef HRESULT (WINAPI *PFN_CreateImageSurface8)(void*, UINT, UINT, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CopyRects8)(void*, void*, const RECT*, UINT, void*, const POINT*);
typedef HRESULT (WINAPI *PFN_BeginEndScene8)(void*);
typedef HRESULT (WINAPI *PFN_Clear8)(void*, DWORD, const void*, DWORD, DWORD, float, DWORD);
typedef HRESULT (WINAPI *PFN_SetTexture8)(void*, DWORD, void*);
typedef HRESULT (WINAPI *PFN_DrawPrimitive8)(void*, DWORD, UINT, UINT);
typedef HRESULT (WINAPI *PFN_DrawPrimitiveUP8)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (WINAPI *PFN_SetVertexShader8)(void*, DWORD);
typedef HRESULT (WINAPI *PFN_SetStreamSource8)(void*, UINT, void*, UINT);

typedef DWORD (WINAPI *PFN_TexSetPriority)(void*, DWORD);
typedef void (WINAPI *PFN_TexPreLoad)(void*);
typedef HRESULT (WINAPI *PFN_TexGetSurfaceLevel)(void*, UINT, void**);
typedef HRESULT (WINAPI *PFN_SurfLockRect)(void*, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_SurfUnlockRect)(void*);
typedef HRESULT (WINAPI *PFN_VBLock)(void*, UINT, UINT, BYTE**, DWORD);
typedef HRESULT (WINAPI *PFN_VBUnlock)(void*);

#define D3DFMT_R5G6B5   23
#define D3DFMT_X1R5G5B5 24
#define D3DFMT_A4R4G4B4 26
#define D3DFMT_A8R8G8B8 21
#define D3DFVF_XYZRHW   0x004
#define D3DFVF_TEX1     0x100
#define D3DPT_TRIANGLESTRIP 5
#define D3DPT_TRIANGLEFAN   6

int main(void) {
    /* 1. Verify SetEnvironmentVariableA / GetEnvironmentVariableA */
    if (!SetEnvironmentVariableA("AETHERWIN_RENDER_TEST", "PASS")) {
        printf("FAIL: SetEnvironmentVariableA\n");
        return 1;
    }
    char envbuf[32];
    DWORD elen = GetEnvironmentVariableA("AETHERWIN_RENDER_TEST", envbuf, sizeof(envbuf));
    if (elen != 4 || strcmp(envbuf, "PASS") != 0) {
        printf("FAIL: GetEnvironmentVariableA (%lu, %s)\n", (unsigned long)elen, envbuf);
        return 2;
    }

    HMODULE d3d8_mod = LoadLibraryA("d3d8.dll");
    if (!d3d8_mod) return 3;
    PFN_Direct3DCreate8 pCreate8 = (PFN_Direct3DCreate8)GetProcAddress(d3d8_mod, "Direct3DCreate8");
    FakeComObj* d3d8 = (FakeComObj*)pCreate8(220);
    if (!d3d8) return 4;

    D3DPRESENT_PARAMETERS_MIN pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.Windowed = TRUE;
    pp.SwapEffect = 1;

    FakeComObj* dev = NULL;
    PFN_CreateDevice8 fnCreateDev = (PFN_CreateDevice8)(d3d8->lpVtbl[15]);
    if (fnCreateDev(d3d8, 0, 1, NULL, 0x20, &pp, (void**)&dev) != 0 || !dev) {
        printf("FAIL: CreateDevice\n");
        return 5;
    }

    /* 2. Missing slots: Slot8_5 ResourceManagerDiscardBytes & Slot8_25 CreateRenderTarget */
    PFN_ResourceManagerDiscardBytes fnDiscard = (PFN_ResourceManagerDiscardBytes)(dev->lpVtbl[5]);
    if (fnDiscard(dev, 0) != 0) return 6;

    FakeComObj* rt = NULL;
    PFN_CreateRenderTarget8 fnCreateRT = (PFN_CreateRenderTarget8)(dev->lpVtbl[25]);
    if (fnCreateRT(dev, 64, 64, D3DFMT_A8R8G8B8, 0, TRUE, (void**)&rt) != 0 || !rt) {
        printf("FAIL: CreateRenderTarget\n");
        return 7;
    }

    /* 3. Backbuffer background via CreateImageSurface(R5G6B5) -> CopyRects -> GetBackBuffer */
    FakeComObj* img_bg = NULL;
    PFN_CreateImageSurface8 fnCreateImg = (PFN_CreateImageSurface8)(dev->lpVtbl[27]);
    if (fnCreateImg(dev, 8, 8, D3DFMT_R5G6B5, (void**)&img_bg) != 0 || !img_bg) return 8;

    D3DLOCKED_RECT_MIN lr;
    PFN_SurfLockRect fnLock = (PFN_SurfLockRect)(img_bg->lpVtbl[9]);
    PFN_SurfUnlockRect fnUnlock = (PFN_SurfUnlockRect)(img_bg->lpVtbl[10]);
    if (fnLock(img_bg, &lr, NULL, 0) != 0 || !lr.pBits) return 9;
    for (int y = 0; y < 8; ++y) {
        uint16_t* row = (uint16_t*)((BYTE*)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < 8; ++x) row[x] = 0xF800; /* Pure Red R5G6B5 -> A must be 255 */
    }
    fnUnlock(img_bg);

    FakeComObj* bb = NULL;
    PFN_GetBackBuffer8 fnGetBB = (PFN_GetBackBuffer8)(dev->lpVtbl[16]);
    if (fnGetBB(dev, 0, 0, (void**)&bb) != 0 || !bb) return 10;

    /* 4. Texture 1 populated via ImageSurface(X1R5G5B5) -> CopyRects -> GetSurfaceLevel */
    FakeComObj* tex1 = NULL;
    PFN_CreateTexture8 fnCreateTex = (PFN_CreateTexture8)(dev->lpVtbl[20]);
    if (fnCreateTex(dev, 4, 4, 1, 0, D3DFMT_A4R4G4B4, 1, (void**)&tex1) != 0 || !tex1) return 11;
    PFN_TexSetPriority fnSetPri = (PFN_TexSetPriority)(tex1->lpVtbl[7]);
    PFN_TexPreLoad fnPreLoad = (PFN_TexPreLoad)(tex1->lpVtbl[9]);
    fnSetPri(tex1, 0);
    fnPreLoad(tex1);

    FakeComObj* tex1_surf = NULL;
    PFN_TexGetSurfaceLevel fnGetLvl = (PFN_TexGetSurfaceLevel)(tex1->lpVtbl[15]);
    if (fnGetLvl(tex1, 0, (void**)&tex1_surf) != 0 || !tex1_surf) return 12;

    FakeComObj* img_tex = NULL;
    if (fnCreateImg(dev, 4, 4, D3DFMT_X1R5G5B5, (void**)&img_tex) != 0 || !img_tex) return 13;
    if (((PFN_SurfLockRect)img_tex->lpVtbl[9])(img_tex, &lr, NULL, 0) != 0) return 14;
    for (int y = 0; y < 4; ++y) {
        uint16_t* row = (uint16_t*)((BYTE*)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < 4; ++x) row[x] = 0x03E0; /* Pure Green X1R5G5B5 -> A=255 */
    }
    ((PFN_SurfUnlockRect)img_tex->lpVtbl[10])(img_tex);

    PFN_CopyRects8 fnCopyRects = (PFN_CopyRects8)(dev->lpVtbl[28]);
    if (fnCopyRects(dev, img_tex, NULL, 0, tex1_surf, NULL) != 0) return 15;

    /* 5. Texture 2 populated via GetSurfaceLevel -> LockRect / UnlockRect directly */
    FakeComObj* tex2 = NULL;
    if (fnCreateTex(dev, 4, 4, 1, 0, D3DFMT_R5G6B5, 1, (void**)&tex2) != 0 || !tex2) return 16;
    FakeComObj* tex2_surf = NULL;
    if (((PFN_TexGetSurfaceLevel)tex2->lpVtbl[15])(tex2, 0, (void**)&tex2_surf) != 0 || !tex2_surf) return 17;
    if (((PFN_SurfLockRect)tex2_surf->lpVtbl[9])(tex2_surf, &lr, NULL, 0) != 0) return 18;
    for (int y = 0; y < 4; ++y) {
        uint16_t* row = (uint16_t*)((BYTE*)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < 4; ++x) row[x] = 0x001F; /* Pure Blue R5G6B5 -> A=255 */
    }
    ((PFN_SurfUnlockRect)tex2_surf->lpVtbl[10])(tex2_surf);

    /* 6. Vertex buffer for DrawPrimitive(TRIANGLEFAN) */
    FakeComObj* vb = NULL;
    PFN_CreateVB8 fnCreateVB = (PFN_CreateVB8)(dev->lpVtbl[23]);
    if (fnCreateVB(dev, 4 * sizeof(VtxNoDiffuse), 0, D3DFVF_XYZRHW | D3DFVF_TEX1, 0, (void**)&vb) != 0 || !vb) return 19;
    VtxNoDiffuse* vb_ptr = NULL;
    if (((PFN_VBLock)vb->lpVtbl[11])(vb, 0, 0, (BYTE**)&vb_ptr, 0) != 0 || !vb_ptr) return 20;
    vb_ptr[0] = (VtxNoDiffuse){10.0f, 10.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    vb_ptr[1] = (VtxNoDiffuse){50.0f, 10.0f, 0.0f, 1.0f, 1.0f, 0.0f};
    vb_ptr[2] = (VtxNoDiffuse){50.0f, 50.0f, 0.0f, 1.0f, 1.0f, 1.0f};
    vb_ptr[3] = (VtxNoDiffuse){10.0f, 50.0f, 0.0f, 1.0f, 0.0f, 1.0f};
    ((PFN_VBUnlock)vb->lpVtbl[12])(vb);

    PFN_Clear8 fnClear = (PFN_Clear8)(dev->lpVtbl[36]);
    PFN_BeginEndScene8 fnBegin = (PFN_BeginEndScene8)(dev->lpVtbl[34]);
    PFN_BeginEndScene8 fnEnd = (PFN_BeginEndScene8)(dev->lpVtbl[35]);
    PFN_SetTexture8 fnSetTex = (PFN_SetTexture8)(dev->lpVtbl[61]);
    PFN_SetVertexShader8 fnSetVS = (PFN_SetVertexShader8)(dev->lpVtbl[76]);
    PFN_SetStreamSource8 fnSetStream = (PFN_SetStreamSource8)(dev->lpVtbl[83]);
    PFN_DrawPrimitiveUP8 fnDrawUP = (PFN_DrawPrimitiveUP8)(dev->lpVtbl[72]);
    PFN_DrawPrimitive8 fnDraw = (PFN_DrawPrimitive8)(dev->lpVtbl[70]);
    PFN_Present8 fnPresent = (PFN_Present8)(dev->lpVtbl[15]);

    /* Frame: Clear Target -> CopyRects(->BackBuffer) -> BeginScene -> DrawPrimitiveUP(Strip) -> Clear(Z-only) -> DrawPrimitive(Fan) -> EndScene -> Present */
    fnClear(dev, 0, NULL, 3 /* TARGET | ZBUFFER */, 0xFF000000, 1.0f, 0);
    if (fnCopyRects(dev, img_bg, NULL, 0, bb, NULL) != 0) return 21;

    fnBegin(dev);
    fnSetVS(dev, D3DFVF_XYZRHW | D3DFVF_TEX1);
    fnSetTex(dev, 0, tex1);
    VtxNoDiffuse strip[4] = {
        {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f},
        {32.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f},
        {0.0f, 32.0f, 0.0f, 1.0f, 0.0f, 1.0f},
        {32.0f, 32.0f, 0.0f, 1.0f, 1.0f, 1.0f},
    };
    fnDrawUP(dev, D3DPT_TRIANGLESTRIP, 2, strip, sizeof(VtxNoDiffuse));

    /* Mid-frame Z-only Clear must NOT discard earlier draw calls! */
    fnClear(dev, 0, NULL, 2 /* D3DCLEAR_ZBUFFER only */, 0, 1.0f, 0);

    fnSetTex(dev, 0, tex2);
    fnSetStream(dev, 0, vb, sizeof(VtxNoDiffuse));
    fnDraw(dev, D3DPT_TRIANGLEFAN, 0, 2);

    fnEnd(dev);
    fnPresent(dev, NULL, NULL, NULL, NULL);

    printf("D3D8_RENDER_OK\n");
    fflush(stdout);
    ExitProcess(0);
    return 0;
}
