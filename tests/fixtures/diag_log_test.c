#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>

typedef struct FakeComObj {
    void** lpVtbl;
} FakeComObj;

typedef void* (WINAPI *PFN_Direct3DCreate9)(UINT);
typedef HRESULT (WINAPI *PFN_CreateDevice9)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
typedef HRESULT (WINAPI *PFN_CreateTexture9)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**, void*);
typedef HRESULT (WINAPI *PFN_BeginEndScene)(void*);
typedef HRESULT (WINAPI *PFN_Present9)(void*, const void*, const void*, HWND, const void*);

int main(void) {
    /* 1. Trigger repeated VFS misses to test LogOnceOrCount + [DIAG][SUMMARY] */
    for (int i = 0; i < 3; ++i) {
        HANDLE h = CreateFileA("missing_resource.dat", GENERIC_READ, FILE_SHARE_READ,
                               NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            printf("FAIL: unexpected file handle\n");
            return 1;
        }
    }

    /* 2. Trigger GetProcAddress miss */
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    FARPROC missing = GetProcAddress(k32, "NonExistentDiagFunc");
    if (missing != NULL) {
        printf("FAIL: expected NULL proc\n");
        return 2;
    }

    /* 3. Exercise D3D9 device/texture/scene/present logs */
    HMODULE d3d9_mod = LoadLibraryA("d3d9.dll");
    if (!d3d9_mod) {
        printf("FAIL: LoadLibraryA(d3d9.dll)\n");
        return 3;
    }
    PFN_Direct3DCreate9 pCreate9 = (PFN_Direct3DCreate9)GetProcAddress(d3d9_mod, "Direct3DCreate9");
    if (!pCreate9) {
        printf("FAIL: Direct3DCreate9 not found\n");
        return 4;
    }
    FakeComObj* d3d = (FakeComObj*)pCreate9(32);
    if (!d3d) {
        printf("FAIL: Direct3DCreate9 returned NULL\n");
        return 5;
    }

    DWORD pp[14];
    for (int i = 0; i < 14; ++i) pp[i] = 0;
    pp[0] = 640;
    pp[1] = 480;
    FakeComObj* dev = NULL;
    PFN_CreateDevice9 fnCreateDev = (PFN_CreateDevice9)(d3d->lpVtbl[16]);
    if (fnCreateDev(d3d, 0, 1, NULL, 0x20, pp, (void**)&dev) != 0 || !dev) {
        printf("FAIL: CreateDevice\n");
        return 6;
    }

    FakeComObj* tex = NULL;
    PFN_CreateTexture9 fnCreateTex = (PFN_CreateTexture9)(dev->lpVtbl[23]);
    if (fnCreateTex(dev, 64, 64, 1, 0, 21, 1, (void**)&tex, NULL) != 0 || !tex) {
        printf("FAIL: CreateTexture\n");
        return 7;
    }

    PFN_BeginEndScene fnBegin = (PFN_BeginEndScene)(dev->lpVtbl[41]);
    PFN_BeginEndScene fnEnd = (PFN_BeginEndScene)(dev->lpVtbl[42]);
    PFN_Present9 fnPresent = (PFN_Present9)(dev->lpVtbl[17]);
    fnBegin(dev);
    fnEnd(dev);
    fnPresent(dev, NULL, NULL, NULL, NULL);

    printf("DIAG_TEST_OK\n");
    ExitProcess(7);
    return 0;
}
