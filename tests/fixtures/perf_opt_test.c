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

typedef struct Vertex2DUV {
    float x, y, z, rhw;
    DWORD diffuse;
    float u, v;
} Vertex2DUV;

typedef void* (WINAPI *PFN_Direct3DCreate8)(UINT);
typedef HRESULT (WINAPI *PFN_CreateDevice8)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
typedef HRESULT (WINAPI *PFN_Present8)(void*, const void*, const void*, HWND, const void*);
typedef HRESULT (WINAPI *PFN_CreateTexture8)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (WINAPI *PFN_BeginEndScene8)(void*);
typedef HRESULT (WINAPI *PFN_Clear8)(void*, DWORD, const RECT*, DWORD, DWORD, float, DWORD);
typedef HRESULT (WINAPI *PFN_SetRenderState8)(void*, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_SetTexture8)(void*, DWORD, void*);
typedef HRESULT (WINAPI *PFN_DrawPrimitiveUP8)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (WINAPI *PFN_SetVertexShader8)(void*, DWORD);
typedef HRESULT (WINAPI *PFN_TexLockRect)(void*, UINT, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_TexUnlockRect)(void*, UINT);

static void emit_out(const char* msg) {
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), msg, (DWORD)strlen(msg), &written, NULL);
}

int main(void) {
    HMODULE hD3D8 = LoadLibraryA("d3d8.dll");
    if (!hD3D8) {
        emit_out("FAIL: LoadLibrary d3d8.dll\n");
        return 1;
    }
    PFN_Direct3DCreate8 pCreate8 = (PFN_Direct3DCreate8)GetProcAddress(hD3D8, "Direct3DCreate8");
    if (!pCreate8) {
        emit_out("FAIL: GetProcAddress Direct3DCreate8\n");
        return 2;
    }
    FakeComObj* d3d = (FakeComObj*)pCreate8(220);
    if (!d3d) {
        emit_out("FAIL: Direct3DCreate8\n");
        return 3;
    }

    D3DPRESENT_PARAMETERS_MIN pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.BackBufferFormat = 22;
    pp.BackBufferCount = 1;
    pp.SwapEffect = 1;
    pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = TRUE;
    pp.AutoDepthStencilFormat = 75;

    FakeComObj* dev = NULL;
    PFN_CreateDevice8 fnCreateDev = (PFN_CreateDevice8)d3d->lpVtbl[15];
    if (fnCreateDev(d3d, 0, 1, NULL, 0x20, &pp, (void**)&dev) != 0 || !dev) {
        emit_out("FAIL: CreateDevice\n");
        return 4;
    }

    PFN_CreateTexture8 fnCreateTex = (PFN_CreateTexture8)dev->lpVtbl[20];
    FakeComObj* tex = NULL;
    if (fnCreateTex(dev, 16, 16, 1, 0, 21, 1, (void**)&tex) != 0 || !tex) {
        emit_out("FAIL: CreateTexture\n");
        return 5;
    }

    // Write initial texture pattern, then test D3DLOCK_READONLY (0x10) path
    D3DLOCKED_RECT_MIN lr;
    memset(&lr, 0, sizeof(lr));
    PFN_TexLockRect fnTexLock = (PFN_TexLockRect)tex->lpVtbl[16];
    PFN_TexUnlockRect fnTexUnlock = (PFN_TexUnlockRect)tex->lpVtbl[17];
    if (fnTexLock(tex, 0, &lr, NULL, 0) == 0 && lr.pBits) {
        for (int y = 0; y < 16; ++y) {
            DWORD* row = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
            for (int x = 0; x < 16; ++x) {
                row[x] = 0xFF0080FFU;
            }
        }
        fnTexUnlock(tex, 0);
    }
    if (fnTexLock(tex, 0, &lr, NULL, 0x10) == 0) {
        fnTexUnlock(tex, 0);
    }

    PFN_Clear8 fnClear = (PFN_Clear8)dev->lpVtbl[36];
    PFN_BeginEndScene8 fnBegin = (PFN_BeginEndScene8)dev->lpVtbl[34];
    PFN_BeginEndScene8 fnEnd = (PFN_BeginEndScene8)dev->lpVtbl[35];
    PFN_Present8 fnPresent = (PFN_Present8)dev->lpVtbl[15];
    PFN_SetRenderState8 fnSetRS = (PFN_SetRenderState8)dev->lpVtbl[50];
    PFN_SetTexture8 fnSetTex = (PFN_SetTexture8)dev->lpVtbl[61];
    PFN_SetVertexShader8 fnSetFVF = (PFN_SetVertexShader8)dev->lpVtbl[76];
    PFN_DrawPrimitiveUP8 fnDrawUP = (PFN_DrawPrimitiveUP8)dev->lpVtbl[72];

    Vertex2DUV quad[4] = {
        {10.0f, 10.0f, 0.5f, 1.0f, 0xFFFFFFFFU, 0.0f, 0.0f},
        {42.0f, 10.0f, 0.5f, 1.0f, 0xFFFFFFFFU, 1.0f, 0.0f},
        {10.0f, 42.0f, 0.5f, 1.0f, 0xFFFFFFFFU, 0.0f, 1.0f},
        {42.0f, 42.0f, 0.5f, 1.0f, 0xFFFFFFFFU, 1.0f, 1.0f},
    };

    DWORD last_t = GetTickCount();
    for (int f = 0; f < 125; ++f) {
        fnClear(dev, 0, NULL, 3, 0xFF102030U, 1.0f, 0);
        fnBegin(dev);

        fnSetFVF(dev, 0x0144U);  // XYZRHW | DIFFUSE | TEX1
        fnSetRS(dev, 27, 1);     // ALPHABLENDENABLE = TRUE
        fnSetTex(dev, 0, tex);
        for (int s = 0; s < 8; ++s) {
            fnDrawUP(dev, 5, 2, quad, sizeof(Vertex2DUV));
        }
        // State-changed draw (different texture=NULL, opaque)
        fnSetRS(dev, 27, 0);
        fnSetTex(dev, 0, NULL);
        fnDrawUP(dev, 5, 2, quad, sizeof(Vertex2DUV));

        fnEnd(dev);
        fnPresent(dev, NULL, NULL, NULL, NULL);
        last_t += GetTickCount() ? 1 : 0;
        Sleep(0);
    }

    char out[96];
    snprintf(out, sizeof(out), "PERF_OPT_OK frames=125 tick=%lu\n", (unsigned long)last_t);
    emit_out(out);
    ExitProcess(0);
    return 0;
}
