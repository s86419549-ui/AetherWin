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

typedef struct Vertex2D {
    float x, y, z, rhw;
    DWORD diffuse;
} Vertex2D;

typedef void* (WINAPI *PFN_Direct3DCreate8)(UINT);
typedef HRESULT (WINAPI *PFN_CreateDevice8)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
typedef HRESULT (WINAPI *PFN_Present8)(void*, const void*, const void*, HWND, const void*);
typedef HRESULT (WINAPI *PFN_BeginEndScene8)(void*);
typedef HRESULT (WINAPI *PFN_Clear8)(void*, DWORD, const RECT*, DWORD, DWORD, float, DWORD);
typedef HRESULT (WINAPI *PFN_SetTexture8)(void*, DWORD, void*);
typedef HRESULT (WINAPI *PFN_DrawPrimitiveUP8)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (WINAPI *PFN_SetVertexShader8)(void*, DWORD);

static void make_quad(Vertex2D out[4], float x0, float y0, float x1, float y1, DWORD argb) {
    out[0].x = x0; out[0].y = y0; out[0].z = 0.0f; out[0].rhw = 1.0f; out[0].diffuse = argb;
    out[1].x = x1; out[1].y = y0; out[1].z = 0.0f; out[1].rhw = 1.0f; out[1].diffuse = argb;
    out[2].x = x0; out[2].y = y1; out[2].z = 0.0f; out[2].rhw = 1.0f; out[2].diffuse = argb;
    out[3].x = x1; out[3].y = y1; out[3].z = 0.0f; out[3].rhw = 1.0f; out[3].diffuse = argb;
}

int main(void) {
    HMODULE d3d8_mod = LoadLibraryA("d3d8.dll");
    if (!d3d8_mod) return 1;
    PFN_Direct3DCreate8 pCreate8 = (PFN_Direct3DCreate8)GetProcAddress(d3d8_mod, "Direct3DCreate8");
    if (!pCreate8) return 2;
    FakeComObj* d3d8 = (FakeComObj*)pCreate8(220);
    if (!d3d8) return 3;

    D3DPRESENT_PARAMETERS_MIN pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.Windowed = TRUE;
    pp.SwapEffect = 1;

    FakeComObj* dev = NULL;
    if (((PFN_CreateDevice8)d3d8->lpVtbl[15])(d3d8, 0, 1, NULL, 0x20, &pp, (void**)&dev) != 0 || !dev) {
        return 4;
    }

    PFN_Present8 fnPresent = (PFN_Present8)(dev->lpVtbl[15]);
    PFN_BeginEndScene8 fnBegin = (PFN_BeginEndScene8)(dev->lpVtbl[34]);
    PFN_BeginEndScene8 fnEnd = (PFN_BeginEndScene8)(dev->lpVtbl[35]);
    PFN_Clear8 fnClear = (PFN_Clear8)(dev->lpVtbl[36]);
    PFN_SetTexture8 fnSetTex = (PFN_SetTexture8)(dev->lpVtbl[61]);
    PFN_DrawPrimitiveUP8 fnDrawUP = (PFN_DrawPrimitiveUP8)(dev->lpVtbl[72]);
    PFN_SetVertexShader8 fnSetVS = (PFN_SetVertexShader8)(dev->lpVtbl[76]);

    Vertex2D q[4];
    const DWORD kFvfXyzrhwDiffuse = 0x44U; /* D3DFVF_XYZRHW | D3DFVF_DIFFUSE */

    /* Frame 1: Clear(TARGET|ZBUFFER) to black, draw blue HUD panel + green playfield */
    fnClear(dev, 0, NULL, 3 /* TARGET | ZBUFFER */, 0xFF000000U, 1.0f, 0);
    fnBegin(dev);
    fnSetTex(dev, 0, NULL);
    fnSetVS(dev, kFvfXyzrhwDiffuse);
    make_quad(q, 440.0f, 40.0f, 600.0f, 200.0f, 0xFF2060FFU);
    fnDrawUP(dev, 5 /* TRIANGLESTRIP */, 2, q, sizeof(Vertex2D));
    make_quad(q, 32.0f, 16.0f, 416.0f, 464.0f, 0xFF00AA00U);
    fnDrawUP(dev, 5 /* TRIANGLESTRIP */, 2, q, sizeof(Vertex2D));
    fnEnd(dev);
    fnPresent(dev, NULL, NULL, NULL, NULL);

    /* Frame 2: Clear(ZBUFFER) ONLY, redraw ONLY playfield (red) + small dirty HUD tile (yellow) */
    fnClear(dev, 0, NULL, 2 /* ZBUFFER */, 0xFF000000U, 1.0f, 0);
    fnBegin(dev);
    fnSetTex(dev, 0, NULL);
    fnSetVS(dev, kFvfXyzrhwDiffuse);
    make_quad(q, 32.0f, 16.0f, 416.0f, 464.0f, 0xFFFF3030U);
    fnDrawUP(dev, 5 /* TRIANGLESTRIP */, 2, q, sizeof(Vertex2D));
    make_quad(q, 480.0f, 100.0f, 520.0f, 120.0f, 0xFFFFFF00U);
    fnDrawUP(dev, 5 /* TRIANGLESTRIP */, 2, q, sizeof(Vertex2D));
    fnEnd(dev);
    fnPresent(dev, NULL, NULL, NULL, NULL);

    puts("PERSISTENT_BB_OK");
    fflush(stdout);
    ExitProcess(0);
    return 0;
}
