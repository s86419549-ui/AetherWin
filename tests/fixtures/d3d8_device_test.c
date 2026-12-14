#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <objbase.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct FakeComObj {
    void** lpVtbl;
} FakeComObj;

typedef HRESULT (WINAPI *PFN_QueryInterface)(void*, const GUID*, void**);
typedef ULONG (WINAPI *PFN_AddRefRelease)(void*);
typedef HRESULT (WINAPI *PFN_CreateDevice8)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
typedef HRESULT (WINAPI *PFN_GetDirect3D8)(void*, void**);
typedef HRESULT (WINAPI *PFN_GetDeviceCaps8)(void*, void*);
typedef HRESULT (WINAPI *PFN_GetDisplayMode8)(void*, void*);
typedef HRESULT (WINAPI *PFN_GetCreationParameters8)(void*, void*);
typedef HRESULT (WINAPI *PFN_SetCursorProperties8)(void*, UINT, UINT, void*);
typedef HRESULT (WINAPI *PFN_CreateImageSurface8)(void*, UINT, UINT, DWORD, void**);
typedef HRESULT (WINAPI *PFN_SetViewport8)(void*, const void*);
typedef HRESULT (WINAPI *PFN_GetViewport8)(void*, void*);
typedef HRESULT (WINAPI *PFN_SurfaceGetDesc8)(void*, void*);
typedef HRESULT (WINAPI *PFN_SurfaceLockRect8)(void*, void*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_SurfaceUnlockRect8)(void*);
typedef void* (WINAPI *PFN_Direct3DCreate8)(UINT);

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

typedef struct D3DDISPLAYMODE_MIN {
    UINT Width;
    UINT Height;
    UINT RefreshRate;
    DWORD Format;
} D3DDISPLAYMODE_MIN;

typedef struct D3DDEVICE_CREATION_PARAMETERS_MIN {
    UINT AdapterOrdinal;
    DWORD DeviceType;
    HWND hFocusWindow;
    DWORD BehaviorFlags;
} D3DDEVICE_CREATION_PARAMETERS_MIN;

typedef struct D3DVIEWPORT_MIN {
    DWORD X;
    DWORD Y;
    DWORD Width;
    DWORD Height;
    float MinZ;
    float MaxZ;
} D3DVIEWPORT_MIN;

typedef struct D3DSURFACE_DESC_MIN {
    DWORD Format;
    DWORD Type;
    DWORD Usage;
    DWORD Pool;
    UINT Size;
    DWORD MultiSampleType;
    UINT Width;
    UINT Height;
} D3DSURFACE_DESC_MIN;

typedef struct D3DLOCKED_RECT_MIN {
    INT Pitch;
    void* pBits;
} D3DLOCKED_RECT_MIN;

int main(void) {
    volatile uint32_t canary_before = 0x11223344U;
    volatile uint32_t canary_after = 0xAABBCCDDU;

    /* 1. Direct3D8 creation + IDirect3DDevice8 slots 6, 7, 8, 9, 10, 27, 40, 41 */
    HMODULE hD3D8 = LoadLibraryA("d3d8.dll");
    if (!hD3D8) {
        printf("FAIL_LOAD_D3D8\n");
        ExitProcess(1);
    }
    PFN_Direct3DCreate8 pCreate8 = (PFN_Direct3DCreate8)GetProcAddress(hD3D8, "Direct3DCreate8");
    if (!pCreate8) {
        printf("FAIL_GPA_D3D8\n");
        ExitProcess(2);
    }

    FakeComObj* d3d8 = (FakeComObj*)pCreate8(220); /* D3D_SDK_VERSION */
    if (!d3d8 || !d3d8->lpVtbl) {
        printf("FAIL_CREATE_D3D8\n");
        ExitProcess(3);
    }

    HWND dummyWnd = (HWND)(uintptr_t)0x00010010U;
    D3DPRESENT_PARAMETERS_MIN pp;
    ZeroMemory(&pp, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.BackBufferFormat = 22;
    pp.Windowed = TRUE;

    FakeComObj* dev = NULL;
    PFN_CreateDevice8 fnCreateDevice = (PFN_CreateDevice8)d3d8->lpVtbl[15];
    if (FAILED(fnCreateDevice(d3d8, 0, 1, dummyWnd, 0x20, &pp, (void**)&dev)) || !dev) {
        printf("FAIL_CREATE_DEV8\n");
        ExitProcess(4);
    }

    /* Slot 6: GetDirect3D */
    FakeComObj* parentD3D = NULL;
    if (FAILED(((PFN_GetDirect3D8)dev->lpVtbl[6])(dev, (void**)&parentD3D)) || parentD3D != d3d8) {
        printf("FAIL_SLOT6_GETD3D\n");
        ExitProcess(5);
    }
    ((PFN_AddRefRelease)parentD3D->lpVtbl[2])(parentD3D);

    /* Slot 7: GetDeviceCaps with canary guard after 212 bytes */
    struct {
        uint8_t bytes[212];
        uint32_t tail_guard;
    } capsBuf;
    ZeroMemory(&capsBuf, sizeof(capsBuf));
    capsBuf.tail_guard = 0x55667788U;
    if (FAILED(((PFN_GetDeviceCaps8)dev->lpVtbl[7])(dev, capsBuf.bytes)) ||
        capsBuf.tail_guard != 0x55667788U) {
        printf("FAIL_SLOT7_CAPS\n");
        ExitProcess(6);
    }
    uint32_t maxTexW = 0, maxTexH = 0;
    memcpy(&maxTexW, capsBuf.bytes + 88, 4);
    memcpy(&maxTexH, capsBuf.bytes + 92, 4);
    if (maxTexW < 2048 || maxTexH < 2048) {
        printf("FAIL_CAPS_VALS %u %u\n", maxTexW, maxTexH);
        ExitProcess(7);
    }

    /* Slot 8: GetDisplayMode */
    D3DDISPLAYMODE_MIN mode;
    ZeroMemory(&mode, sizeof(mode));
    if (FAILED(((PFN_GetDisplayMode8)dev->lpVtbl[8])(dev, &mode)) ||
        mode.Width != 640 || mode.Height != 480 || mode.Format != 22) {
        printf("FAIL_SLOT8_MODE\n");
        ExitProcess(8);
    }

    /* Slot 9: GetCreationParameters */
    D3DDEVICE_CREATION_PARAMETERS_MIN cparams;
    ZeroMemory(&cparams, sizeof(cparams));
    if (FAILED(((PFN_GetCreationParameters8)dev->lpVtbl[9])(dev, &cparams)) ||
        cparams.hFocusWindow != dummyWnd || cparams.BehaviorFlags != 0x20) {
        printf("FAIL_SLOT9_PARAMS\n");
        ExitProcess(9);
    }

    /* Slot 27: CreateImageSurface + GetDesc(8) + LockRect(9) + UnlockRect(10) */
    FakeComObj* surf = NULL;
    if (FAILED(((PFN_CreateImageSurface8)dev->lpVtbl[27])(dev, 64, 32, 21, (void**)&surf)) || !surf) {
        printf("FAIL_SLOT27_SURF\n");
        ExitProcess(10);
    }
    D3DSURFACE_DESC_MIN sdesc;
    ZeroMemory(&sdesc, sizeof(sdesc));
    if (FAILED(((PFN_SurfaceGetDesc8)surf->lpVtbl[8])(surf, &sdesc)) ||
        sdesc.Width != 64 || sdesc.Height != 32 || sdesc.Format != 21) {
        printf("FAIL_SURF_DESC\n");
        ExitProcess(11);
    }
    D3DLOCKED_RECT_MIN lrect;
    ZeroMemory(&lrect, sizeof(lrect));
    if (FAILED(((PFN_SurfaceLockRect8)surf->lpVtbl[9])(surf, &lrect, NULL, 0)) ||
        !lrect.pBits || lrect.Pitch != 64 * 4) {
        printf("FAIL_SURF_LOCK\n");
        ExitProcess(12);
    }
    memset(lrect.pBits, 0x7F, (size_t)lrect.Pitch * 32);
    if (FAILED(((PFN_SurfaceUnlockRect8)surf->lpVtbl[10])(surf))) {
        printf("FAIL_SURF_UNLOCK\n");
        ExitProcess(13);
    }

    /* Slot 10: SetCursorProperties (4 args) */
    if (FAILED(((PFN_SetCursorProperties8)dev->lpVtbl[10])(dev, 0, 0, surf))) {
        printf("FAIL_SLOT10_CURSOR\n");
        ExitProcess(14);
    }

    /* Slot 40: SetViewport & Slot 41: GetViewport */
    D3DVIEWPORT_MIN vpIn = {16, 24, 384, 448, 0.0f, 1.0f};
    D3DVIEWPORT_MIN vpOut;
    ZeroMemory(&vpOut, sizeof(vpOut));
    if (FAILED(((PFN_SetViewport8)dev->lpVtbl[40])(dev, &vpIn)) ||
        FAILED(((PFN_GetViewport8)dev->lpVtbl[41])(dev, &vpOut)) ||
        vpOut.X != 16 || vpOut.Y != 24 || vpOut.Width != 384 || vpOut.Height != 448) {
        printf("FAIL_VIEWPORT\n");
        ExitProcess(15);
    }

    ((PFN_AddRefRelease)surf->lpVtbl[2])(surf);
    ((PFN_AddRefRelease)dev->lpVtbl[2])(dev);
    ((PFN_AddRefRelease)d3d8->lpVtbl[2])(d3d8);

    /* 2. Win32 / GDI / OLE / WinMM stdcall stack balance checks */
    SYSTEM_INFO si;
    ZeroMemory(&si, sizeof(si));
    GetSystemInfo(&si);
    if (si.dwPageSize != 4096) {
        printf("FAIL_SYSINFO\n");
        ExitProcess(16);
    }

    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(&pp, &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.State != MEM_COMMIT) {
        printf("FAIL_VQUERY\n");
        ExitProcess(17);
    }

    if (CompareStringA(0x0411, NORM_IGNORECASE, "Th07", -1, "th07", -1) != CSTR_EQUAL ||
        CompareStringW(0x0411, NORM_IGNORECASE, L"PCB", -1, L"pcb", -1) != CSTR_EQUAL) {
        printf("FAIL_CMPSTR\n");
        ExitProcess(18);
    }

    char loc[32] = {0}, tf[32] = {0}, df[32] = {0}, envv[32] = {0}, ctitle[32] = {0};
    GetLocaleInfoA(0x0411, LOCALE_IDEFAULTANSICODEPAGE, loc, sizeof(loc));
    GetTimeFormatA(0x0411, 0, NULL, NULL, tf, sizeof(tf));
    GetDateFormatA(0x0411, 0, NULL, NULL, df, sizeof(df));
    GetEnvironmentVariableA("NO_SUCH_VAR", envv, sizeof(envv));
    GetConsoleTitleA(ctitle, sizeof(ctitle));
    if (strcmp(loc, "932") != 0 || tf[0] == '\0' || df[0] == '\0') {
        printf("FAIL_LOCALE_TIME\n");
        ExitProcess(19);
    }

    if (IsBadReadPtr(&pp, sizeof(pp)) != FALSE || IsBadWritePtr(&pp, sizeof(pp)) != FALSE ||
        IsBadCodePtr((FARPROC)fnCreateDevice) != FALSE) {
        printf("FAIL_ISBADPTR\n");
        ExitProcess(20);
    }

    HFONT font = CreateFontA(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             SHIFTJIS_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             DEFAULT_QUALITY, DEFAULT_PITCH, "MS Gothic");
    if (!font) {
        printf("FAIL_FONT\n");
        ExitProcess(21);
    }
    HDC hdc = GetDC(NULL);
    HGDIOBJ prevFont = SelectObject(hdc, font);
    SetTextColor(hdc, RGB(255, 128, 64));
    SetBkMode(hdc, TRANSPARENT);
    TextOutA(hdc, 10, 10, "th07", 4);
    SelectObject(hdc, prevFont);
    ReleaseDC(NULL, hdc);
    DeleteObject(font);

    if (CoInitialize(NULL) != S_OK) {
        printf("FAIL_COINIT\n");
        ExitProcess(22);
    }
    void* unk = (void*)(uintptr_t)1;
    HRESULT coRes = CoCreateInstance(&GUID_NULL, NULL, CLSCTX_INPROC_SERVER, &GUID_NULL, &unk);
    if (coRes != E_NOINTERFACE || unk != NULL) {
        printf("FAIL_COCREATE\n");
        ExitProcess(23);
    }
    CoUninitialize();

    TIMECAPS tc;
    ZeroMemory(&tc, sizeof(tc));
    if (timeGetDevCaps(&tc, sizeof(tc)) != TIMERR_NOERROR || tc.wPeriodMin != 1) {
        printf("FAIL_TIMECAPS\n");
        ExitProcess(24);
    }
    MMRESULT tid = timeSetEvent(16, 1, NULL, 0, 1);
    if (tid == 0) {
        printf("FAIL_TIMESETEVENT\n");
        ExitProcess(25);
    }
    timeKillEvent(tid);

    HMIDIOUT hmo = NULL;
    if (midiOutOpen(&hmo, 0, 0, 0, 0) != MMSYSERR_NOERROR || !hmo) {
        printf("FAIL_MIDIOPEN\n");
        ExitProcess(26);
    }
    midiOutReset(hmo);
    midiOutShortMsg(hmo, 0x007F3C90);
    midiOutClose(hmo);

    RECT wa;
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    AttachThreadInput(1001, 1002, TRUE);
    SetActiveWindow(dummyWnd);
    UINT_PTR ut = SetTimer(dummyWnd, 7, 16, NULL);
    KillTimer(dummyWnd, ut);
    BYTE kbd[256] = {0};
    SetKeyboardState(kbd);
    {
        typedef BOOL (WINAPI *PFN_WINNLSEnableIME)(HWND, BOOL);
        PFN_WINNLSEnableIME pEnableIme =
            (PFN_WINNLSEnableIME)GetProcAddress(GetModuleHandleA("user32.dll"), "WINNLSEnableIME");
        if (!pEnableIme || !pEnableIme(dummyWnd, FALSE)) {
            printf("FAIL_WINNLSEnableIME\n");
            ExitProcess(28);
        }
    }
    PostThreadMessageA(1001, WM_USER, 1, 2);
    MsgWaitForMultipleObjects(0, NULL, FALSE, 0, QS_ALLINPUT);
    SetCursor(NULL);

    if (canary_before != 0x11223344U || canary_after != 0xAABBCCDDU) {
        printf("FAIL_STACK_CANARY\n");
        ExitProcess(27);
    }

    printf("D3D8_TEST_OK caps=%ux%u vp=%lux%lu\n", maxTexW, maxTexH, vpOut.Width, vpOut.Height);
    fflush(stdout);
    ExitProcess(0);
    return 0;
}
