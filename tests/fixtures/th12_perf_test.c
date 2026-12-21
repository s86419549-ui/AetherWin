#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct { float x, y; } VEC2;
typedef struct { float x, y, z; } VEC3;
typedef struct { float x, y, z, w; } VEC4;
typedef struct { float m[16]; } MAT4;
typedef struct { DWORD X, Y, Width, Height; float MinZ, MaxZ; } VP9;
typedef struct { UINT Width, Height, Depth, MipLevels; DWORD Format, ResourceType, ImageFileFormat; } IMGINFO;

typedef struct {
    UINT BackBufferWidth, BackBufferHeight;
    DWORD BackBufferFormat;
    UINT BackBufferCount;
    DWORD MultiSampleType, MultiSampleQuality, SwapEffect;
    HWND hDeviceWindow;
    BOOL Windowed, EnableAutoDepthStencil;
    DWORD AutoDepthStencilFormat, Flags;
    UINT FullScreen_RefreshRateInHz, PresentationInterval;
} PP9;

typedef struct { DWORD dwSize, dwFlags, dwBufferBytes, dwReserved; void* lpwfxFormat; GUID guid3DAlgorithm; } DSBDESC;
typedef struct { WORD wFormatTag, nChannels; DWORD nSamplesPerSec, nAvgBytesPerSec; WORD nBlockAlign, wBitsPerSample, cbSize; } WFX;

typedef void* (__stdcall *FnDirect3DCreate9)(UINT);
typedef HRESULT (__stdcall *FnDirectSoundCreate8)(const void*, void**, void*);

typedef MAT4* (__stdcall *FnLookAtLH)(MAT4*, const VEC3*, const VEC3*, const VEC3*);
typedef MAT4* (__stdcall *FnPerspFovLH)(MAT4*, float, float, float, float);
typedef MAT4* (__stdcall *FnMatMul)(MAT4*, const MAT4*, const MAT4*);
typedef MAT4* (__stdcall *FnMatTrans)(MAT4*, float, float, float);
typedef MAT4* (__stdcall *FnMatRot)(MAT4*, float);
typedef VEC3* (__stdcall *FnVec3Norm)(VEC3*, const VEC3*);
typedef VEC2* (__stdcall *FnVec2Norm)(VEC2*, const VEC2*);
typedef VEC4* (__stdcall *FnVec3Transform)(VEC4*, const VEC3*, const MAT4*);
typedef VEC3* (__stdcall *FnVec3Project)(VEC3*, const VEC3*, const VP9*, const MAT4*, const MAT4*, const MAT4*);
typedef VEC3* (__stdcall *FnVec3ProjectArray)(VEC3*, UINT, const VEC3*, UINT, const VP9*, const MAT4*, const MAT4*, const MAT4*, UINT);
typedef HRESULT (__stdcall *FnCreateTexture)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (__stdcall *FnCreateTexFromMemEx)(void*, const void*, UINT, UINT, UINT, UINT, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, IMGINFO*, void*, void**);
typedef HRESULT (__stdcall *FnLoadSurfFromMemFile)(void*, const void*, const RECT*, const void*, UINT, const RECT*, DWORD, DWORD, IMGINFO*);
typedef HRESULT (__stdcall *FnLoadSurfFromMem)(void*, const void*, const RECT*, const void*, DWORD, UINT, const void*, const RECT*, DWORD, DWORD);
typedef HRESULT (__stdcall *FnLoadSurfFromSurf)(void*, const void*, const RECT*, void*, const void*, const RECT*, DWORD, DWORD);

static uint32_t ComCall0(void* obj, int slot) {
    void** vt = *(void***)obj;
    return ((uint32_t(__stdcall*)(void*))vt[slot])(obj);
}

static uint32_t ComCreateDevice9(void* d3d9, PP9* pp, void** out_dev) {
    void** vt = *(void***)d3d9;
    return ((uint32_t(__stdcall*)(void*, UINT, DWORD, HWND, DWORD, PP9*, void**))vt[16])(
        d3d9, 0, 1, NULL, 0x20, pp, out_dev);
}

static uint32_t ComCreateVB9(void* dev, UINT len, DWORD fvf, void** out_vb) {
    void** vt = *(void***)dev;
    return ((uint32_t(__stdcall*)(void*, UINT, DWORD, DWORD, DWORD, void**, void*))vt[26])(
        dev, len, 0, fvf, 0, out_vb, NULL);
}

static uint32_t ComCreateOffscreen9(void* dev, UINT w, UINT h, DWORD fmt, void** out_s) {
    void** vt = *(void***)dev;
    return ((uint32_t(__stdcall*)(void*, UINT, UINT, DWORD, DWORD, void**, void*))vt[36])(
        dev, w, h, fmt, 0, out_s, NULL);
}

static uint32_t ComTexGetSurf9(void* tex, UINT lvl, void** out_s) {
    void** vt = *(void***)tex;
    return ((uint32_t(__stdcall*)(void*, UINT, void**))vt[18])(tex, lvl, out_s);
}

static uint32_t ComPresent9(void* dev) {
    void** vt = *(void***)dev;
    return ((uint32_t(__stdcall*)(void*, const void*, const void*, HWND, const void*))vt[17])(
        dev, NULL, NULL, NULL, NULL);
}

static uint32_t ComCreateSoundBuf(void* ds, const DSBDESC* desc, void** out_buf) {
    void** vt = *(void***)ds;
    return ((uint32_t(__stdcall*)(void*, const DSBDESC*, void**, void*))vt[3])(
        ds, desc, out_buf, NULL);
}

static BOOL CALLBACK LocaleEnumCb(LPSTR s) {
    (void)s;
    return TRUE;
}

static const uint8_t kPng2x2[77] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
    0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D,
    0x24, 0x00, 0x00, 0x00, 0x14, 0x49, 0x44, 0x41,
    0x54, 0x78, 0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0,
    0xFF, 0x3F, 0x08, 0x31, 0x00, 0x49, 0x10, 0x1B,
    0x00, 0x4F, 0xC2, 0x08, 0xF8, 0xC8, 0x89, 0x27,
    0x78, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E,
    0x44, 0xAE, 0x42, 0x60, 0x82
};

static void EmitStdout(const char* s) {
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), s, (DWORD)strlen(s), &written, NULL);
}

int main(void) {
    HMODULE hD3dx = LoadLibraryA("d3dx9_40.dll");
    HMODULE hD3d9 = LoadLibraryA("d3d9.dll");
    HMODULE hDs = LoadLibraryA("dsound.dll");
    if (!hD3dx || !hD3d9 || !hDs) {
        EmitStdout("FAIL_LOAD_DLL\n");
        ExitProcess(1);
    }

    FnDirect3DCreate9 pD3DCreate9 = (FnDirect3DCreate9)GetProcAddress(hD3d9, "Direct3DCreate9");
    FnDirectSoundCreate8 pDSCreate8 = (FnDirectSoundCreate8)GetProcAddress(hDs, "DirectSoundCreate8");

    FnLookAtLH pLookAt = (FnLookAtLH)GetProcAddress(hD3dx, "D3DXMatrixLookAtLH");
    FnPerspFovLH pPersp = (FnPerspFovLH)GetProcAddress(hD3dx, "D3DXMatrixPerspectiveFovLH");
    FnMatMul pMul = (FnMatMul)GetProcAddress(hD3dx, "D3DXMatrixMultiply");
    FnMatTrans pTrans = (FnMatTrans)GetProcAddress(hD3dx, "D3DXMatrixTranslation");
    FnMatRot pRotX = (FnMatRot)GetProcAddress(hD3dx, "D3DXMatrixRotationX");
    FnMatRot pRotY = (FnMatRot)GetProcAddress(hD3dx, "D3DXMatrixRotationY");
    FnMatRot pRotZ = (FnMatRot)GetProcAddress(hD3dx, "D3DXMatrixRotationZ");
    FnVec3Norm pV3Norm = (FnVec3Norm)GetProcAddress(hD3dx, "D3DXVec3Normalize");
    FnVec2Norm pV2Norm = (FnVec2Norm)GetProcAddress(hD3dx, "D3DXVec2Normalize");
    FnVec3Transform pV3Trans = (FnVec3Transform)GetProcAddress(hD3dx, "D3DXVec3Transform");
    FnVec3Project pV3Proj = (FnVec3Project)GetProcAddress(hD3dx, "D3DXVec3Project");
    FnVec3ProjectArray pV3ProjArr = (FnVec3ProjectArray)GetProcAddress(hD3dx, "D3DXVec3ProjectArray");
    FnCreateTexture pCreateTex = (FnCreateTexture)GetProcAddress(hD3dx, "D3DXCreateTexture");
    FnCreateTexFromMemEx pCreateTexMemEx = (FnCreateTexFromMemEx)GetProcAddress(hD3dx, "D3DXCreateTextureFromFileInMemoryEx");
    FnLoadSurfFromMemFile pLoadSurfFile = (FnLoadSurfFromMemFile)GetProcAddress(hD3dx, "D3DXLoadSurfaceFromFileInMemory");
    FnLoadSurfFromMem pLoadSurfMem = (FnLoadSurfFromMem)GetProcAddress(hD3dx, "D3DXLoadSurfaceFromMemory");
    FnLoadSurfFromSurf pLoadSurfSurf = (FnLoadSurfFromSurf)GetProcAddress(hD3dx, "D3DXLoadSurfaceFromSurface");

    if (!pD3DCreate9 || !pDSCreate8 || !pLookAt || !pPersp || !pMul || !pTrans ||
        !pRotX || !pRotY || !pRotZ || !pV3Norm || !pV2Norm || !pV3Trans ||
        !pV3Proj || !pV3ProjArr || !pCreateTex || !pCreateTexMemEx ||
        !pLoadSurfFile || !pLoadSurfMem || !pLoadSurfSurf) {
        EmitStdout("FAIL_MISSING_PROC\n");
        ExitProcess(2);
    }

    // 1. Test D3DX9 math + stack alignment
    VEC3 eye = {0.0f, 0.0f, -10.0f}, at = {0.0f, 0.0f, 0.0f}, up = {0.0f, 1.0f, 0.0f};
    MAT4 view, proj, prod, trans, rx, ry, rz;
    pLookAt(&view, &eye, &at, &up);
    pPersp(&proj, 0.5235988f, 4.0f / 3.0f, 1.0f, 100.0f);
    pMul(&prod, &view, &proj);
    pTrans(&trans, 1.0f, 2.0f, 3.0f);
    pRotX(&rx, 0.5f);
    pRotY(&ry, 0.5f);
    pRotZ(&rz, 0.5f);

    VEC3 v3 = {3.0f, 4.0f, 0.0f}, v3n;
    VEC2 v2 = {3.0f, 4.0f}, v2n;
    VEC4 v4;
    pV3Norm(&v3n, &v3);
    pV2Norm(&v2n, &v2);
    pV3Trans(&v4, &at, &trans);
    if (fabs(v3n.x - 0.6f) > 0.01 || fabs(v2n.y - 0.8f) > 0.01 || fabs(v4.x - 1.0f) > 0.01) {
        EmitStdout("FAIL_MATH\n");
        ExitProcess(3);
    }

    VP9 vp = {0, 0, 640, 480, 0.0f, 1.0f};
    MAT4 ident = {{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}};
    VEC3 pts[2] = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 5.0f}};
    VEC3 out1, outArr[2];
    pV3Proj(&out1, &pts[0], &vp, &proj, &view, &ident);
    pV3ProjArr(outArr, sizeof(VEC3), pts, sizeof(VEC3), &vp, &proj, &view, &ident, 2);
    if (fabs(out1.x - 320.0f) > 1.0 || fabs(outArr[0].y - 240.0f) > 1.0) {
        EmitStdout("FAIL_PROJ\n");
        ExitProcess(4);
    }

    // 2. Test missing user32.dll & kernel32.dll APIs
    INT_PTR dlg = DialogBoxParamA(NULL, NULL, NULL, NULL, 0);
    EndDialog(NULL, 1);
    GetDlgItem(NULL, 100);
    IsDlgButtonChecked(NULL, 101);
    FindWindowA("STATIC", NULL);
    SetForegroundWindow(NULL);
    RECT rc = {0, 0, 0, 0};
    DrawTextA(NULL, "ABCD", 4, &rc, DT_CALCRECT);
    if (dlg != 1 || rc.right != 32 || rc.bottom != 16) {
        EmitStdout("FAIL_USER32\n");
        ExitProcess(5);
    }

    LCID lcid = GetUserDefaultLCID();
    SetConsoleCtrlHandler(NULL, TRUE);
    BOOL valid_cp = IsValidCodePage(932);
    BOOL valid_loc = IsValidLocale(0x0411, 1);
    WCHAR loc_buf[16];
    GetLocaleInfoW(0x0411, LOCALE_IDEFAULTANSICODEPAGE, loc_buf, 16);
    EnumSystemLocalesA(LocaleEnumCb, 1);
    char fmt_buf[64];
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, 2, 0, fmt_buf, sizeof(fmt_buf), NULL);
    DWORD exit_code = 99;
    GetExitCodeProcess(GetCurrentProcess(), &exit_code);
    DWORD written = 0;
    WriteConsoleA(GetStdHandle(STD_OUTPUT_HANDLE), "K", 1, &written, NULL);
    WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), L"W", 1, &written, NULL);
    FindResourceA(NULL, "NOPE", "RT_RCDATA");
    LoadResource(NULL, NULL);
    LockResource(NULL);
    FreeResource(NULL);
    SizeofResource(NULL, NULL);
    if (lcid != 0x0411 || !valid_cp || !valid_loc || exit_code != 0) {
        EmitStdout("FAIL_KERNEL32\n");
        ExitProcess(6);
    }

    // 3. D3D9 device + PNG decode + ColorKey + Surface loads
    void* d3d9 = pD3DCreate9(32);
    PP9 pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.BackBufferFormat = 21;
    pp.Windowed = TRUE;
    void* dev = NULL;
    if (!d3d9 || ComCreateDevice9(d3d9, &pp, &dev) != 0 || !dev) {
        EmitStdout("FAIL_D3D9_DEV\n");
        ExitProcess(7);
    }

    void* tex_png = NULL;
    IMGINFO info;
    memset(&info, 0, sizeof(info));
    if (pCreateTexMemEx(dev, kPng2x2, sizeof(kPng2x2), 0xFFFFFFFFU, 0xFFFFFFFFU, 1, 0, 21, 1,
                        0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFF00FFU, &info, NULL, &tex_png) != 0 ||
        !tex_png || info.Width != 2 || info.Height != 2) {
        EmitStdout("FAIL_PNG_TEX\n");
        ExitProcess(8);
    }

    void* s_png = NULL;
    ComTexGetSurf9(tex_png, 0, &s_png);
    void* s_off = NULL;
    ComCreateOffscreen9(dev, 2, 2, 21, &s_off);
    if (s_off) {
        pLoadSurfFile(s_off, NULL, NULL, kPng2x2, sizeof(kPng2x2), NULL, 1, 0xFFFF00FFU, NULL);
        RECT sr = {0, 0, 2, 2};
        DWORD raw_px[4] = {0xFFFF0000U, 0xFFFF00FFU, 0xFF00FF00U, 0xFF0000FFU};
        pLoadSurfMem(s_off, NULL, NULL, raw_px, 21, 8, NULL, &sr, 1, 0xFFFF00FFU);
        if (s_png) {
            pLoadSurfSurf(s_png, NULL, NULL, s_off, NULL, NULL, 1, 0);
        }
        ComCall0(s_off, 2);
    }
    if (s_png) ComCall0(s_png, 2);

    // Check decoded pixel via LockRect: (1,0) magenta must be color-keyed to alpha=0
    typedef struct { INT Pitch; void* pBits; } LOCKED_RECT;
    LOCKED_RECT lr = {0, NULL};
    void** tvt = *(void***)tex_png;
    ((uint32_t(__stdcall*)(void*, UINT, LOCKED_RECT*, const RECT*, DWORD))tvt[19])(tex_png, 0, &lr, NULL, 0x10);
    if (!lr.pBits) {
        EmitStdout("FAIL_PNG_LOCK\n");
        ExitProcess(9);
    }
    DWORD* px = (DWORD*)lr.pBits;
    DWORD p0 = px[0];
    DWORD p1 = px[1];
    ((uint32_t(__stdcall*)(void*, UINT))tvt[20])(tex_png, 0);
    if ((p0 & 0x00FFFFFFU) != 0x00FF0000U || (p1 >> 24) != 0) {
        EmitStdout("FAIL_PNG_COLORKEY\n");
        ExitProcess(10);
    }
    ComCall0(tex_png, 2);

    // 4. DirectSound8 + 125-frame create/release leak check
    void* ds = NULL;
    pDSCreate8(NULL, &ds, NULL);
    WFX wfx;
    memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = 1;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 44100;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = 44100 * 4;
    DSBDESC dsb;
    memset(&dsb, 0, sizeof(dsb));
    dsb.dwSize = sizeof(dsb);
    dsb.dwBufferBytes = 4096;
    dsb.lpwfxFormat = &wfx;

    HANDLE heap = GetProcessHeap();
    for (int i = 0; i < 125; ++i) {
        void* tex = NULL;
        pCreateTex(dev, 64, 64, 1, 0, 21, 0, &tex);
        void* vb = NULL;
        ComCreateVB9(dev, 256, 0x144, &vb);
        void* sb = NULL;
        if (ds) ComCreateSoundBuf(ds, &dsb, &sb);
        void* mem = HeapAlloc(heap, 0, 1024);
        if (mem) HeapFree(heap, 0, mem);
        if (sb) ComCall0(sb, 2);
        if (vb) ComCall0(vb, 2);
        if (tex) ComCall0(tex, 2);
        ComPresent9(dev);
    }

    if (ds) ComCall0(ds, 2);

    // 5. D3D9 RenderTarget ping-pong + StretchRect + EvictManagedResources + GetRasterStatus
    {
        void* tex7 = NULL;
        void* tex8 = NULL;
        void* s7 = NULL;
        void* s8 = NULL;
        void* bb = NULL;
        void* cur_rt = NULL;
        typedef struct { float x, y, z, rhw; DWORD color; float u, v; } RHW_VTX;
        RHW_VTX quad[4] = {
            {31.5f,  15.5f,  0.0f, 1.0f, 0xFFFFFFFFU, 0.05f, 0.0333f},
            {415.5f, 15.5f,  0.0f, 1.0f, 0xFFFFFFFFU, 0.65f, 0.0333f},
            {31.5f,  463.5f, 0.0f, 1.0f, 0xFFFFFFFFU, 0.05f, 0.9667f},
            {415.5f, 463.5f, 0.0f, 1.0f, 0xFFFFFFFFU, 0.65f, 0.9667f},
        };
        void** dvt = *(void***)dev;
        // EvictManagedResources (slot 5) & GetRasterStatus (slot 19)
        DWORD evict_hr = ((DWORD(__stdcall*)(void*))dvt[5])(dev);
        DWORD rs[2] = {99, 99};
        DWORD ras_hr = ((DWORD(__stdcall*)(void*, UINT, void*))dvt[19])(dev, 0, rs);
        if (evict_hr != 0 || ras_hr != 0 || rs[0] != 0 || rs[1] != 0) {
            EmitStdout("FAIL_D3D9_SLOT5_19\n");
            ExitProcess(11);
        }
        // Create two 640x480 X8R8G8B8 (fmt=22) D3DUSAGE_RENDERTARGET (usage=1) textures
        ((DWORD(__stdcall*)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**, void*))dvt[23])(
            dev, 640, 480, 1, 1, 22, 0, &tex7, NULL);
        ((DWORD(__stdcall*)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**, void*))dvt[23])(
            dev, 640, 480, 1, 1, 22, 0, &tex8, NULL);
        if (!tex7 || !tex8) {
            EmitStdout("FAIL_RT_TEX\n");
            ExitProcess(12);
        }
        ComTexGetSurf9(tex7, 0, &s7);
        ComTexGetSurf9(tex8, 0, &s8);
        ((DWORD(__stdcall*)(void*, UINT, UINT, DWORD, void**))dvt[18])(dev, 0, 0, 0, &bb);

        // Ping-pong: RT=tex7 -> Clear -> Draw -> verify GetRenderTarget returns s7
        ((DWORD(__stdcall*)(void*, DWORD, void*))dvt[37])(dev, 0, s7);
        ((DWORD(__stdcall*)(void*, DWORD, void**))dvt[38])(dev, 0, &cur_rt);
        if (cur_rt != s7) {
            EmitStdout("FAIL_GET_RT\n");
            ExitProcess(13);
        }
        ComCall0(cur_rt, 2);
        ((DWORD(__stdcall*)(void*))dvt[41])(dev);  // BeginScene
        ((DWORD(__stdcall*)(void*, DWORD, const void*, DWORD, DWORD, float, DWORD))dvt[43])(
            dev, 0, NULL, 3, 0xFF204060U, 1.0f, 0);
        ((DWORD(__stdcall*)(void*, DWORD))dvt[89])(dev, 0x144);  // SetFVF
        ((DWORD(__stdcall*)(void*, DWORD, UINT, const void*, UINT))dvt[83])(dev, 5, 2, quad, sizeof(RHW_VTX));

        // RT=tex8 -> Clear -> draw tex7 onto tex8
        ((DWORD(__stdcall*)(void*, DWORD, void*))dvt[37])(dev, 0, s8);
        ((DWORD(__stdcall*)(void*, DWORD, void*))dvt[65])(dev, 0, tex7);  // SetTexture
        ((DWORD(__stdcall*)(void*, DWORD, UINT, const void*, UINT))dvt[83])(dev, 5, 2, quad, sizeof(RHW_VTX));

        // RT=backbuffer -> StretchRect(bb -> tex7) -> Clear -> draw tex7 (SRC=ONE, DST=ZERO)
        ((DWORD(__stdcall*)(void*, DWORD, void*))dvt[37])(dev, 0, bb);
        ((DWORD(__stdcall*)(void*, void*, const RECT*, void*, const RECT*, DWORD))dvt[34])(
            dev, bb, NULL, s7, NULL, 0);
        ((DWORD(__stdcall*)(void*, DWORD, const void*, DWORD, DWORD, float, DWORD))dvt[43])(
            dev, 0, NULL, 3, 0xFF000000U, 1.0f, 0);
        ((DWORD(__stdcall*)(void*, DWORD, DWORD))dvt[57])(dev, 19, 2);  // SRCBLEND=ONE
        ((DWORD(__stdcall*)(void*, DWORD, DWORD))dvt[57])(dev, 20, 1);  // DESTBLEND=ZERO
        ((DWORD(__stdcall*)(void*, DWORD, void*))dvt[65])(dev, 0, tex7);
        ((DWORD(__stdcall*)(void*, DWORD, UINT, const void*, UINT))dvt[83])(dev, 5, 2, quad, sizeof(RHW_VTX));
        ((DWORD(__stdcall*)(void*))dvt[42])(dev);  // EndScene
        ComPresent9(dev);

        if (bb) ComCall0(bb, 2);
        if (s8) ComCall0(s8, 2);
        if (s7) ComCall0(s7, 2);
        ComCall0(tex8, 2);
        ComCall0(tex7, 2);
    }

    ComCall0(dev, 2);
    ComCall0(d3d9, 2);

    EmitStdout("TH12_PERF_OK\n");
    ExitProcess(0);
    return 0;
}
