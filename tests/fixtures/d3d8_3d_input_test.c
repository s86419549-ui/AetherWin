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

typedef struct D3DVIEWPORT8_MIN {
    DWORD X;
    DWORD Y;
    DWORD Width;
    DWORD Height;
    float MinZ;
    float MaxZ;
} D3DVIEWPORT8_MIN;

typedef struct D3DLOCKED_RECT_MIN {
    int Pitch;
    void* pBits;
} D3DLOCKED_RECT_MIN;

typedef struct Vertex3D {
    float x, y, z;
    DWORD diffuse;
    float u, v;
} Vertex3D;

typedef struct Vertex2DNoUV {
    float x, y, z, rhw;
    DWORD diffuse;
} Vertex2DNoUV;

typedef struct Vertex2DUV {
    float x, y, z, rhw;
    DWORD diffuse;
    float u, v;
} Vertex2DUV;

typedef struct DIJOYSTATE_MIN {
    LONG lX, lY, lZ;
    LONG lRx, lRy, lRz;
    LONG rglSlider[2];
    DWORD rgdwPOV[4];
    BYTE rgbButtons[32];
} DIJOYSTATE_MIN;

typedef struct DIPROPHEADER_MIN {
    DWORD dwSize;
    DWORD dwHeaderSize;
    DWORD dwObj;
    DWORD dwHow;
} DIPROPHEADER_MIN;

typedef struct DIPROPRANGE_MIN {
    DIPROPHEADER_MIN diph;
    LONG lMin;
    LONG lMax;
} DIPROPRANGE_MIN;

typedef struct JOYINFOEX_MIN {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwXpos;
    DWORD dwYpos;
    DWORD dwZpos;
    DWORD dwRpos;
    DWORD dwUpos;
    DWORD dwVpos;
    DWORD dwButtons;
    DWORD dwButtonNumber;
    DWORD dwPOV;
    DWORD dwReserved1;
    DWORD dwReserved2;
} JOYINFOEX_MIN;

typedef struct XINPUT_GAMEPAD_MIN {
    WORD wButtons;
    BYTE bLeftTrigger;
    BYTE bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
} XINPUT_GAMEPAD_MIN;

typedef struct XINPUT_STATE_MIN {
    DWORD dwPacketNumber;
    XINPUT_GAMEPAD_MIN Gamepad;
} XINPUT_STATE_MIN;

typedef void* (WINAPI *PFN_Direct3DCreate8)(UINT);
typedef HRESULT (WINAPI *PFN_CreateDevice8)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
typedef HRESULT (WINAPI *PFN_Present8)(void*, const void*, const void*, HWND, const void*);
typedef HRESULT (WINAPI *PFN_GetBackBuffer8)(void*, UINT, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CreateTexture8)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CreateImageSurface8)(void*, UINT, UINT, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CopyRects8)(void*, void*, const RECT*, UINT, void*, const POINT*);
typedef HRESULT (WINAPI *PFN_BeginEndScene8)(void*);
typedef HRESULT (WINAPI *PFN_Clear8)(void*, DWORD, const RECT*, DWORD, DWORD, float, DWORD);
typedef HRESULT (WINAPI *PFN_SetTransform8)(void*, DWORD, const float*);
typedef HRESULT (WINAPI *PFN_SetViewport8)(void*, const D3DVIEWPORT8_MIN*);
typedef HRESULT (WINAPI *PFN_SetRenderState8)(void*, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_SetTexture8)(void*, DWORD, void*);
typedef HRESULT (WINAPI *PFN_SetTSS8)(void*, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_DrawPrimitiveUP8)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (WINAPI *PFN_SetVertexShader8)(void*, DWORD);

typedef HRESULT (WINAPI *PFN_TexLockRect)(void*, UINT, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_TexUnlockRect)(void*, UINT);
typedef HRESULT (WINAPI *PFN_SurfLockRect)(void*, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_SurfUnlockRect)(void*);

typedef HRESULT (WINAPI *PFN_DirectInput8Create)(HINSTANCE, DWORD, const void*, void**, void*);
typedef HRESULT (WINAPI *PFN_DI8_CreateDevice)(void*, const void*, void**, void*);
typedef HRESULT (WINAPI *PFN_DI8_EnumDevices)(void*, DWORD, void*, void*, DWORD);
typedef HRESULT (WINAPI *PFN_DIDev_EnumObjects)(void*, void*, void*, DWORD);
typedef HRESULT (WINAPI *PFN_DIDev_SetProperty)(void*, const void*, const void*);
typedef HRESULT (WINAPI *PFN_DIDev_Acquire)(void*);
typedef HRESULT (WINAPI *PFN_DIDev_GetDeviceState)(void*, DWORD, void*);
typedef HRESULT (WINAPI *PFN_DIDev_Poll)(void*);

typedef UINT (WINAPI *PFN_joyGetNumDevs)(void);
typedef UINT (WINAPI *PFN_joyGetPosEx)(UINT, JOYINFOEX_MIN*);
typedef DWORD (WINAPI *PFN_XInputGetState)(DWORD, XINPUT_STATE_MIN*);

static const GUID kIidIDirectInput8A = {0xBF798030, 0x483A, 0x4DA2, {0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00}};
static const GUID kGuidSysKeyboard = {0x6F1D2B61, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
static const GUID kGuidJoystick = {0x6F1D2B70, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};

static int g_enum_dev_count = 0;
static int g_enum_axis_count = 0;
static int g_enum_pov_count = 0;

static BOOL CALLBACK EnumDevCb(const void* inst, void* ref) {
    (void)inst;
    (void)ref;
    ++g_enum_dev_count;
    return TRUE;
}

static BOOL CALLBACK EnumObjCb(const BYTE* inst, void* ref) {
    (void)ref;
    DWORD dwType = *(const DWORD*)(inst + 24);
    if ((dwType & 0x03U) != 0) ++g_enum_axis_count;
    if ((dwType & 0x10U) != 0) ++g_enum_pov_count;
    return TRUE;
}

static uint32_t FloatBits(float v) {
    uint32_t b = 0;
    memcpy(&b, &v, sizeof(b));
    return b;
}

int main(void) {
    /* --- Part 1: D3D8 3D, Clear(pRects), Viewport, Fog, TSS, Untextured FVF --- */
    HMODULE d3d8_mod = LoadLibraryA("d3d8.dll");
    if (!d3d8_mod) return 1;
    PFN_Direct3DCreate8 pCreate8 = (PFN_Direct3DCreate8)GetProcAddress(d3d8_mod, "Direct3DCreate8");
    FakeComObj* d3d8 = (FakeComObj*)pCreate8(220);
    if (!d3d8) return 2;

    D3DPRESENT_PARAMETERS_MIN pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.Windowed = TRUE;
    pp.SwapEffect = 1;

    FakeComObj* dev = NULL;
    if (((PFN_CreateDevice8)d3d8->lpVtbl[15])(d3d8, 0, 1, NULL, 0x20, &pp, (void**)&dev) != 0 || !dev) {
        return 3;
    }

    FakeComObj* tex = NULL;
    if (((PFN_CreateTexture8)dev->lpVtbl[20])(dev, 4, 4, 1, 0, 21 /* A8R8G8B8 */, 1, (void**)&tex) != 0 || !tex) {
        return 4;
    }
    D3DLOCKED_RECT_MIN lr;
    if (((PFN_TexLockRect)tex->lpVtbl[16])(tex, 0, &lr, NULL, 0) != 0) return 5;
    for (int y = 0; y < 4; ++y) {
        DWORD* row = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < 4; ++x) row[x] = 0xFFFFFFFFU;
    }
    ((PFN_TexUnlockRect)tex->lpVtbl[17])(tex, 0);

    FakeComObj* img_bg = NULL;
    if (((PFN_CreateImageSurface8)dev->lpVtbl[27])(dev, 640, 480, 23 /* R5G6B5 */, (void**)&img_bg) != 0 || !img_bg) {
        return 6;
    }
    if (((PFN_SurfLockRect)img_bg->lpVtbl[9])(img_bg, &lr, NULL, 0) != 0) return 7;
    for (int y = 0; y < 480; ++y) {
        uint16_t* row = (uint16_t*)((BYTE*)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < 640; ++x) row[x] = 0x001FU; /* Blue menu BG */
    }
    ((PFN_SurfUnlockRect)img_bg->lpVtbl[10])(img_bg);

    FakeComObj* bb = NULL;
    if (((PFN_GetBackBuffer8)dev->lpVtbl[16])(dev, 0, 0, (void**)&bb) != 0 || !bb) return 8;
    if (((PFN_CopyRects8)dev->lpVtbl[28])(dev, img_bg, NULL, 0, bb, NULL) != 0) return 9;

    PFN_SetViewport8 fnSetVP = (PFN_SetViewport8)(dev->lpVtbl[40]);
    PFN_Clear8 fnClear = (PFN_Clear8)(dev->lpVtbl[36]);
    PFN_SetTransform8 fnSetXform = (PFN_SetTransform8)(dev->lpVtbl[37]);
    PFN_SetRenderState8 fnSetRS = (PFN_SetRenderState8)(dev->lpVtbl[50]);
    PFN_SetTexture8 fnSetTex = (PFN_SetTexture8)(dev->lpVtbl[61]);
    PFN_SetTSS8 fnSetTSS = (PFN_SetTSS8)(dev->lpVtbl[63]);
    PFN_SetVertexShader8 fnSetVS = (PFN_SetVertexShader8)(dev->lpVtbl[76]);
    PFN_DrawPrimitiveUP8 fnDrawUP = (PFN_DrawPrimitiveUP8)(dev->lpVtbl[72]);
    PFN_BeginEndScene8 fnBegin = (PFN_BeginEndScene8)(dev->lpVtbl[34]);
    PFN_BeginEndScene8 fnEnd = (PFN_BeginEndScene8)(dev->lpVtbl[35]);
    PFN_Present8 fnPresent = (PFN_Present8)(dev->lpVtbl[15]);

    D3DVIEWPORT8_MIN vp = {32, 16, 384, 448, 0.0f, 1.0f};
    fnSetVP(dev, &vp);

    RECT clear_rect = {32, 16, 416, 464};
    fnClear(dev, 1, &clear_rect, 3 /* TARGET | ZBUFFER */, 0xFF102030U, 1.0f, 0);

    float world[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        2, 0, 0, 1,
    };
    float view[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 10, 1,
    };
    float zn = 1.0f, zf = 100.0f;
    float q = zf / (zf - zn);
    float proj[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, q, 1,
        0, 0, -zn * q, 0,
    };
    fnSetXform(dev, 256 /* WORLD */, world);
    fnSetXform(dev, 2   /* VIEW */, view);
    fnSetXform(dev, 3   /* PROJECTION */, proj);

    fnSetRS(dev, 7   /* ZENABLE */, 1);
    fnSetRS(dev, 14  /* ZWRITEENABLE */, 1);
    fnSetRS(dev, 23  /* ZFUNC */, 4 /* LESSEQUAL */);
    fnSetRS(dev, 22  /* CULLMODE */, 2 /* CW */);
    fnSetRS(dev, 28  /* FOGENABLE */, 1);
    fnSetRS(dev, 34  /* FOGCOLOR */, 0x008090A0U);
    fnSetRS(dev, 35  /* FOGTABLEMODE */, 3 /* LINEAR */);
    fnSetRS(dev, 140 /* FOGVERTEXMODE */, 0 /* NONE */);
    fnSetRS(dev, 36  /* FOGSTART */, FloatBits(5.0f));
    fnSetRS(dev, 37  /* FOGEND */, FloatBits(50.0f));
    fnSetRS(dev, 38  /* FOGDENSITY */, FloatBits(0.05f));
    fnSetRS(dev, 60  /* TEXTUREFACTOR */, 0x80406080U);

    fnSetTSS(dev, 0, 1 /* COLOROP */, 4 /* MODULATE */);
    fnSetTSS(dev, 0, 2 /* COLORARG1 */, 2 /* TEXTURE */);
    fnSetTSS(dev, 0, 3 /* COLORARG2 */, 3 /* TFACTOR */);
    fnSetTSS(dev, 0, 4 /* ALPHAOP */, 2 /* SELECTARG1 */);
    fnSetTSS(dev, 0, 5 /* ALPHAARG1 */, 0 /* DIFFUSE */);

    fnBegin(dev);
    fnSetTex(dev, 0, tex);
    fnSetVS(dev, 0x142 /* XYZ | DIFFUSE | TEX1 */);
    Vertex3D tri3d[3] = {
        {0.0f, 1.0f, 0.0f, 0xFFFFFFFFU, 0.5f, 0.0f},
        {1.0f, -1.0f, 0.0f, 0xFFFFFFFFU, 1.0f, 1.0f},
        {-1.0f, -1.0f, 0.0f, 0xFFFFFFFFU, 0.0f, 1.0f},
    };
    fnDrawUP(dev, 4 /* TRIANGLELIST */, 1, tri3d, sizeof(Vertex3D));

    /* Untextured FVF while texture 0 is still bound -> cmd.texture must be 0 */
    fnSetVS(dev, 0x044 /* XYZRHW | DIFFUSE */);
    Vertex2DNoUV tri2d_no_uv[3] = {
        {40.0f, 40.0f, 0.0f, 1.0f, 0xFF00FF00U},
        {80.0f, 40.0f, 0.0f, 1.0f, 0xFF00FF00U},
        {40.0f, 80.0f, 0.0f, 1.0f, 0xFF00FF00U},
    };
    fnDrawUP(dev, 4, 1, tri2d_no_uv, sizeof(Vertex2DNoUV));

    /* SetTexture(0, NULL) with TEX1 FVF -> cmd.texture must be 0 */
    fnSetTex(dev, 0, NULL);
    fnSetVS(dev, 0x144 /* XYZRHW | DIFFUSE | TEX1 */);
    Vertex2DUV tri2d_null_tex[3] = {
        {100.0f, 40.0f, 0.0f, 1.0f, 0xFFFF0000U, 0.0f, 0.0f},
        {140.0f, 40.0f, 0.0f, 1.0f, 0xFFFF0000U, 1.0f, 0.0f},
        {100.0f, 80.0f, 0.0f, 1.0f, 0xFFFF0000U, 0.0f, 1.0f},
    };
    fnDrawUP(dev, 4, 1, tri2d_null_tex, sizeof(Vertex2DUV));

    fnClear(dev, 0, NULL, 2 /* D3DCLEAR_ZBUFFER */, 0, 1.0f, 0);
    fnEnd(dev);
    fnPresent(dev, NULL, NULL, NULL, NULL);

    /* --- Part 2: Input HLE (disconnected then neutral connected) --- */
    HMODULE di8_mod = LoadLibraryA("dinput8.dll");
    HMODULE winmm_mod = LoadLibraryA("winmm.dll");
    HMODULE xi_mod = LoadLibraryA("xinput1_4.dll");
    if (!di8_mod || !winmm_mod || !xi_mod) return 10;

    PFN_DirectInput8Create pDi8Create = (PFN_DirectInput8Create)GetProcAddress(di8_mod, "DirectInput8Create");
    PFN_joyGetNumDevs pJoyNum = (PFN_joyGetNumDevs)GetProcAddress(winmm_mod, "joyGetNumDevs");
    PFN_joyGetPosEx pJoyPosEx = (PFN_joyGetPosEx)GetProcAddress(winmm_mod, "joyGetPosEx");
    PFN_XInputGetState pXiGetState = (PFN_XInputGetState)GetProcAddress(xi_mod, "XInputGetState");

    FakeComObj* di = NULL;
    if (pDi8Create(GetModuleHandleA(NULL), 0x0800, &kIidIDirectInput8A, (void**)&di, NULL) != 0 || !di) {
        return 11;
    }

    /* Phase A: Disconnected gamepad (poll_count == 0 -> gamepad_count == 0) */
    g_enum_dev_count = 0;
    ((PFN_DI8_EnumDevices)di->lpVtbl[4])(di, 4 /* DI8DEVCLASS_GAMECTRL */, EnumDevCb, NULL, 1);
    if (g_enum_dev_count != 0) {
        printf("FAIL: expected 0 enumerated joysticks when disconnected, got %d\n", g_enum_dev_count);
        return 12;
    }
    if (pJoyNum() != 0) {
        printf("FAIL: expected joyGetNumDevs==0 when disconnected\n");
        return 13;
    }
    JOYINFOEX_MIN jex;
    memset(&jex, 0, sizeof(jex));
    jex.dwSize = sizeof(jex);
    jex.dwFlags = 0xFF;
    if (pJoyPosEx(0, &jex) != 167 /* JOYERR_UNPLUGGED */) {
        printf("FAIL: expected JOYERR_UNPLUGGED when disconnected\n");
        return 14;
    }
    XINPUT_STATE_MIN xst;
    memset(&xst, 0xAA, sizeof(xst));
    if (pXiGetState(0, &xst) != 1167 /* ERROR_DEVICE_NOT_CONNECTED */) {
        printf("FAIL: expected ERROR_DEVICE_NOT_CONNECTED when disconnected\n");
        return 15;
    }

    /* Trigger Poll() -> test_runner switches to gamepad_count=1 neutral + DIK_Z down */
    FakeComObj* di_kbd = NULL;
    FakeComObj* di_joy = NULL;
    ((PFN_DI8_CreateDevice)di->lpVtbl[3])(di, &kGuidSysKeyboard, (void**)&di_kbd, NULL);
    ((PFN_DI8_CreateDevice)di->lpVtbl[3])(di, &kGuidJoystick, (void**)&di_joy, NULL);
    ((PFN_DIDev_Acquire)di_kbd->lpVtbl[7])(di_kbd);
    ((PFN_DIDev_Acquire)di_joy->lpVtbl[7])(di_joy);
    ((PFN_DIDev_Poll)di_kbd->lpVtbl[25])(di_kbd);

    /* Phase B: Connected neutral gamepad */
    g_enum_dev_count = 0;
    ((PFN_DI8_EnumDevices)di->lpVtbl[4])(di, 4, EnumDevCb, NULL, 1);
    if (g_enum_dev_count != 1) {
        printf("FAIL: expected 1 enumerated joystick when connected, got %d\n", g_enum_dev_count);
        return 16;
    }
    if (pJoyNum() != 1) {
        printf("FAIL: expected joyGetNumDevs==1 when connected\n");
        return 17;
    }
    memset(&jex, 0, sizeof(jex));
    jex.dwSize = sizeof(jex);
    jex.dwFlags = 0xFF;
    if (pJoyPosEx(0, &jex) != 0 || jex.dwXpos != 32767 || jex.dwYpos != 32767 ||
        jex.dwZpos != 32767 || jex.dwVpos != 32767 || jex.dwPOV != 0xFFFFU || jex.dwButtons != 0) {
        printf("FAIL: neutral joyGetPosEx invalid (%lu,%lu,%lu,%lu,pov=%lu)\n",
               (unsigned long)jex.dwXpos, (unsigned long)jex.dwYpos,
               (unsigned long)jex.dwZpos, (unsigned long)jex.dwVpos, (unsigned long)jex.dwPOV);
        return 18;
    }
    if (pXiGetState(0, &xst) != 0 || xst.Gamepad.wButtons != 0 ||
        xst.Gamepad.sThumbLX != 0 || xst.Gamepad.sThumbLY != 0) {
        printf("FAIL: neutral XInputGetState invalid\n");
        return 19;
    }

    ((PFN_DIDev_EnumObjects)di_joy->lpVtbl[4])(di_joy, EnumObjCb, NULL, 0);
    if (g_enum_axis_count != 6 || g_enum_pov_count != 1) {
        printf("FAIL: EnumObjects axis=%d pov=%d\n", g_enum_axis_count, g_enum_pov_count);
        return 20;
    }

    DIJOYSTATE_MIN js;
    memset(&js, 0, sizeof(js));
    ((PFN_DIDev_GetDeviceState)di_joy->lpVtbl[9])(di_joy, sizeof(js), &js);
    if (js.lX != 32767 || js.lY != 32767 || js.lZ != 32767 ||
        js.lRx != 32767 || js.lRy != 32767 || js.lRz != 32767 ||
        js.rgdwPOV[0] != 0xFFFFFFFFU || js.rgdwPOV[1] != 0xFFFFFFFFU ||
        js.rgdwPOV[2] != 0xFFFFFFFFU || js.rgdwPOV[3] != 0xFFFFFFFFU) {
        printf("FAIL: default DIJOYSTATE neutral invalid (%ld,%ld,%ld,%ld,%ld,%ld,pov=%lu/%lu)\n",
               js.lX, js.lY, js.lZ, js.lRx, js.lRy, js.lRz,
               (unsigned long)js.rgdwPOV[0], (unsigned long)js.rgdwPOV[1]);
        return 21;
    }

    DIPROPRANGE_MIN pr;
    pr.diph.dwSize = sizeof(pr);
    pr.diph.dwHeaderSize = sizeof(DIPROPHEADER_MIN);
    pr.diph.dwObj = 0;
    pr.diph.dwHow = 0; /* DIPH_DEVICE */
    pr.lMin = -1000;
    pr.lMax = 1000;
    ((PFN_DIDev_SetProperty)di_joy->lpVtbl[6])(di_joy, (const void*)(uintptr_t)4 /* DIPROP_RANGE */, &pr);

    for (int k = 0; k < 4; ++k) {
        memset(&js, 0x55, sizeof(js));
        ((PFN_DIDev_GetDeviceState)di_joy->lpVtbl[9])(di_joy, sizeof(js), &js);
        if (js.lX != 0 || js.lY != 0 || js.lZ != 0 ||
            js.lRx != 0 || js.lRy != 0 || js.lRz != 0 ||
            js.rgdwPOV[0] != 0xFFFFFFFFU || js.rgdwPOV[3] != 0xFFFFFFFFU) {
            printf("FAIL: -1000..1000 DIJOYSTATE neutral invalid (%ld,%ld)\n", js.lX, js.lY);
            return 22;
        }
    }

    /* Pre-filled 0xFF buffers must be zeroed except active DIK_Z */
    BYTE dik_buf[256];
    memset(dik_buf, 0xFF, sizeof(dik_buf));
    ((PFN_DIDev_GetDeviceState)di_kbd->lpVtbl[9])(di_kbd, sizeof(dik_buf), dik_buf);
    if (dik_buf[0x2C /* DIK_Z */] != 0x80 || dik_buf[0xCB] != 0 || dik_buf[0xCD] != 0 || dik_buf[0] != 0) {
        printf("FAIL: DI8 keyboard buffer not properly zeroed\n");
        return 23;
    }

    BYTE vk_buf[256];
    memset(vk_buf, 0xFF, sizeof(vk_buf));
    GetKeyboardState(vk_buf);
    if (vk_buf['Z'] != 0x80 || vk_buf[VK_LEFT] != 0 || vk_buf[VK_RIGHT] != 0) {
        printf("FAIL: user32 GetKeyboardState buffer not properly zeroed\n");
        return 24;
    }

    printf("D3D8_3D_INPUT_OK\n");
    fflush(stdout);
    ExitProcess(0);
    return 0;
}
