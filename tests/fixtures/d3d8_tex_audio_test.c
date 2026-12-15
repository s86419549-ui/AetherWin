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

typedef struct Vertex3D {
    float x, y, z;
    DWORD diffuse;
    float u, v;
} Vertex3D;

typedef struct Vertex2DUV {
    float x, y, z, rhw;
    DWORD diffuse;
    float u, v;
} Vertex2DUV;

typedef struct WAVEFORMATEX_MIN {
    WORD wFormatTag;
    WORD nChannels;
    DWORD nSamplesPerSec;
    DWORD nAvgBytesPerSec;
    WORD nBlockAlign;
    WORD wBitsPerSample;
    WORD cbSize;
} WAVEFORMATEX_MIN;

typedef struct DSBUFFERDESC_MIN {
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwBufferBytes;
    DWORD dwReserved;
    WAVEFORMATEX_MIN* lpwfxFormat;
} DSBUFFERDESC_MIN;

typedef struct DSBPOSITIONNOTIFY_MIN {
    DWORD dwOffset;
    HANDLE hEventNotify;
} DSBPOSITIONNOTIFY_MIN;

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
typedef HRESULT (WINAPI *PFN_SetRenderState8)(void*, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_SetTexture8)(void*, DWORD, void*);
typedef HRESULT (WINAPI *PFN_SetTSS8)(void*, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_DrawPrimitiveUP8)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (WINAPI *PFN_SetVertexShader8)(void*, DWORD);

typedef HRESULT (WINAPI *PFN_TexLockRect)(void*, UINT, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_TexUnlockRect)(void*, UINT);
typedef HRESULT (WINAPI *PFN_SurfLockRect)(void*, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_SurfUnlockRect)(void*);

typedef HRESULT (WINAPI *PFN_DirectSoundCreate8)(const void*, void**, void*);
typedef HRESULT (WINAPI *PFN_DS_CreateSoundBuffer)(void*, const DSBUFFERDESC_MIN*, void**, void*);
typedef HRESULT (WINAPI *PFN_DS_SetCooperativeLevel)(void*, HWND, DWORD);
typedef HRESULT (WINAPI *PFN_DS_DuplicateSoundBuffer)(void*, void*, void**);
typedef HRESULT (WINAPI *PFN_DSB_QueryInterface)(void*, const GUID*, void**);
typedef HRESULT (WINAPI *PFN_DSB_GetCurrentPosition)(void*, DWORD*, DWORD*);
typedef HRESULT (WINAPI *PFN_DSB_Lock)(void*, DWORD, DWORD, void**, DWORD*, void**, DWORD*, DWORD);
typedef HRESULT (WINAPI *PFN_DSB_Play)(void*, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_DSB_SetCurrentPosition)(void*, DWORD);
typedef HRESULT (WINAPI *PFN_DSB_SetVolume)(void*, LONG);
typedef HRESULT (WINAPI *PFN_DSB_SetPan)(void*, LONG);
typedef HRESULT (WINAPI *PFN_DSB_SetFrequency)(void*, DWORD);
typedef HRESULT (WINAPI *PFN_DSB_Stop)(void*);
typedef HRESULT (WINAPI *PFN_DSB_Unlock)(void*, void*, DWORD, void*, DWORD);
typedef HRESULT (WINAPI *PFN_DSN_SetNotificationPositions)(void*, DWORD, const DSBPOSITIONNOTIFY_MIN*);

static const GUID kIidIDirectSoundNotify = {
    0xB0210783U, 0x89CDU, 0x11D0U, {0xAF, 0x08, 0x00, 0xA0, 0xC9, 0x25, 0xCD, 0x16}
};

static FakeComObj* g_bgm_buf = NULL;
static HANDLE g_notify_event = NULL;
static volatile LONG g_refill_count = 0;

static uint32_t float_bits(float f) {
    uint32_t b = 0;
    memcpy(&b, &f, 4);
    return b;
}

static void fill_pcm_pattern(void* ptr, DWORD bytes, int16_t amp) {
    int16_t* dst = (int16_t*)ptr;
    DWORD samples = bytes / 2;
    for (DWORD i = 0; i < samples; ++i) {
        dst[i] = ((i / 32) & 1) ? amp : (int16_t)(-amp);
    }
}

static DWORD WINAPI BgmStreamThread(LPVOID param) {
    (void)param;
    DWORD write_offset = 0;
    for (;;) {
        DWORD w = MsgWaitForMultipleObjects(1, &g_notify_event, FALSE, 2000, 0x04FFU /* QS_ALLINPUT */);
        if (w == WAIT_OBJECT_0 + 1) {
            MSG msg;
            while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    return 0;
                }
            }
            continue;
        }
        if (w == WAIT_OBJECT_0) {
            void *p1 = NULL, *p2 = NULL;
            DWORD b1 = 0, b2 = 0;
            if (g_bgm_buf &&
                ((PFN_DSB_Lock)g_bgm_buf->lpVtbl[11])(g_bgm_buf, write_offset, 8192, &p1, &b1, &p2, &b2, 0) == 0) {
                if (p1 && b1 > 0) fill_pcm_pattern(p1, b1, 16000);
                if (p2 && b2 > 0) fill_pcm_pattern(p2, b2, 16000);
                ((PFN_DSB_Unlock)g_bgm_buf->lpVtbl[19])(g_bgm_buf, p1, b1, p2, b2);
                write_offset = (write_offset + 8192) % 16384;
                InterlockedIncrement(&g_refill_count);
            }
        } else {
            break;
        }
    }
    return 0;
}

int main(void) {
    /* --- Part 1: D3D8 TEXTURE0, Backbuffer Dirty Flag, Fog --- */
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
    if (((PFN_CreateTexture8)dev->lpVtbl[20])(dev, 4, 4, 1, 0, 21, 1, (void**)&tex) != 0 || !tex) {
        return 4;
    }
    D3DLOCKED_RECT_MIN lr;
    if (((PFN_TexLockRect)tex->lpVtbl[16])(tex, 0, &lr, NULL, 0) != 0) return 5;
    memset(lr.pBits, 0xFF, 4 * 4 * 4);
    ((PFN_TexUnlockRect)tex->lpVtbl[17])(tex, 0);

    FakeComObj* img_bg = NULL;
    if (((PFN_CreateImageSurface8)dev->lpVtbl[27])(dev, 8, 8, 23, (void**)&img_bg) != 0 || !img_bg) return 6;
    if (((PFN_SurfLockRect)img_bg->lpVtbl[9])(img_bg, &lr, NULL, 0) != 0) return 7;
    for (int y = 0; y < 8; ++y) {
        uint16_t* row = (uint16_t*)((BYTE*)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < 8; ++x) row[x] = 0xF800; /* Red */
    }
    ((PFN_SurfUnlockRect)img_bg->lpVtbl[10])(img_bg);

    FakeComObj* bb = NULL;
    if (((PFN_GetBackBuffer8)dev->lpVtbl[16])(dev, 0, 0, (void**)&bb) != 0 || !bb) return 8;

    PFN_Present8 fnPresent = (PFN_Present8)(dev->lpVtbl[15]);
    PFN_CopyRects8 fnCopyRects = (PFN_CopyRects8)(dev->lpVtbl[28]);
    PFN_BeginEndScene8 fnBegin = (PFN_BeginEndScene8)(dev->lpVtbl[34]);
    PFN_BeginEndScene8 fnEnd = (PFN_BeginEndScene8)(dev->lpVtbl[35]);
    PFN_Clear8 fnClear = (PFN_Clear8)(dev->lpVtbl[36]);
    PFN_SetTransform8 fnSetXform = (PFN_SetTransform8)(dev->lpVtbl[37]);
    PFN_SetRenderState8 fnSetRS = (PFN_SetRenderState8)(dev->lpVtbl[50]);
    PFN_SetTexture8 fnSetTex = (PFN_SetTexture8)(dev->lpVtbl[61]);
    PFN_SetTSS8 fnSetTSS = (PFN_SetTSS8)(dev->lpVtbl[63]);
    PFN_DrawPrimitiveUP8 fnDrawUP = (PFN_DrawPrimitiveUP8)(dev->lpVtbl[72]);
    PFN_SetVertexShader8 fnSetVS = (PFN_SetVertexShader8)(dev->lpVtbl[76]);

    Vertex2DUV quad2d[4] = {
        {0, 0, 0, 1, 0xFFFFFFFFU, 0, 0},
        {32, 0, 0, 1, 0xFFFFFFFFU, 1, 0},
        {0, 32, 0, 1, 0xFFFFFFFFU, 0, 1},
        {32, 32, 0, 1, 0xFFFFFFFFU, 1, 1},
    };
    Vertex3D tri3d[3] = {
        {0.0f, 1.0f, 0.0f, 0xFFFFFFFFU, 0.0f, 0.0f},
        {1.0f, -1.0f, 0.0f, 0xFFFFFFFFU, 1.0f, 0.0f},
        {-1.0f, -1.0f, 0.0f, 0xFFFFFFFFU, 0.0f, 1.0f},
    };

    /* Frame 1: CopyRects -> BackBuffer must emit BackBuffer quad */
    fnCopyRects(dev, img_bg, NULL, 0, bb, NULL);
    fnBegin(dev);
    fnSetTex(dev, 0, tex);
    fnSetVS(dev, 0x144);
    fnDrawUP(dev, 5, 2, quad2d, sizeof(Vertex2DUV));
    fnEnd(dev);
    fnPresent(dev, NULL, NULL, NULL, NULL);

    /* Frame 2: Z-only clear, NO CopyRects -> must NOT emit BackBuffer quad; 3D draw with TEXTURE0 + LINEAR fog */
    float view[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 500.5f, 1,
    };
    float proj[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1.01f, 1.0f,
        0, 0, -10.1f, 0,
    };
    float tex0[16] = {
        0.496f, 0.0f, 0.0f, 0.0f,
        0.0f, 0.496f, 0.0f, 0.0f,
        0.002f, 0.002f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    fnSetXform(dev, 2, view);
    fnSetXform(dev, 3, proj);
    fnSetXform(dev, 16 /* TEXTURE0 */, tex0);
    fnSetTSS(dev, 0, 24 /* TEXTURETRANSFORMFLAGS */, 2 /* D3DTTFF_COUNT2 */);
    fnSetTSS(dev, 0, 1 /* COLOROP */, 4 /* MODULATE */);
    fnSetTSS(dev, 0, 2 /* COLORARG1 */, 2 /* TEXTURE */);
    fnSetTSS(dev, 0, 3 /* COLORARG2 */, 3 /* TFACTOR */);
    fnSetRS(dev, 60 /* TFACTOR */, 0xFFFFFFFFU);
    fnSetRS(dev, 28 /* FOGENABLE */, 1);
    fnSetRS(dev, 34 /* FOGCOLOR */, 0xFFFEFEFEU);
    fnSetRS(dev, 36 /* FOGSTART */, float_bits(201.0f));
    fnSetRS(dev, 37 /* FOGEND */, float_bits(800.0f));
    fnSetRS(dev, 35 /* FOGTABLEMODE */, 0);
    fnSetRS(dev, 140 /* FOGVERTEXMODE */, 3 /* LINEAR */);

    fnClear(dev, 0, NULL, 2 /* ZBUFFER only */, 0, 1.0f, 0);
    fnBegin(dev);
    fnSetTex(dev, 0, tex);
    fnSetVS(dev, 0x142 /* XYZ | DIFFUSE | TEX1 */);
    fnDrawUP(dev, 4, 1, tri3d, sizeof(Vertex3D));
    fnSetVS(dev, 0x144 /* XYZRHW | DIFFUSE | TEX1 */);
    fnDrawUP(dev, 5, 2, quad2d, sizeof(Vertex2DUV));
    fnEnd(dev);
    fnPresent(dev, NULL, NULL, NULL, NULL);

    /* Frame 3: LockRect/UnlockRect directly on BackBuffer must mark dirty and emit BackBuffer quad with green pixel */
    if (((PFN_SurfLockRect)bb->lpVtbl[9])(bb, &lr, NULL, 0) != 0) return 9;
    ((DWORD*)lr.pBits)[0] = 0xFF00FF00U; /* Green X8R8G8B8 */
    ((PFN_SurfUnlockRect)bb->lpVtbl[10])(bb);
    fnBegin(dev);
    fnSetVS(dev, 0x144);
    fnDrawUP(dev, 5, 2, quad2d, sizeof(Vertex2DUV));
    fnEnd(dev);
    fnPresent(dev, NULL, NULL, NULL, NULL);

    /* --- Part 2: DirectSound8 Ring Buffer Wrap-Around, IDirectSoundNotify, Worker Thread, Volume/Pan --- */
    HMODULE ds_mod = LoadLibraryA("dsound.dll");
    if (!ds_mod) return 10;
    PFN_DirectSoundCreate8 pDsCreate = (PFN_DirectSoundCreate8)GetProcAddress(ds_mod, "DirectSoundCreate8");
    FakeComObj* ds = NULL;
    if (!pDsCreate || pDsCreate(NULL, (void**)&ds, NULL) != 0 || !ds) return 11;
    ((PFN_DS_SetCooperativeLevel)ds->lpVtbl[6])(ds, NULL, 2);

    WAVEFORMATEX_MIN wfx;
    memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = 1;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 44100;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = 44100 * 4;

    DSBUFFERDESC_MIN dsbd;
    memset(&dsbd, 0, sizeof(dsbd));
    dsbd.dwSize = sizeof(dsbd);
    dsbd.dwFlags = 0x100E0U; /* CTRLFREQUENCY | CTRLPAN | CTRLVOLUME | CTRLPOSITIONNOTIFY */
    dsbd.dwBufferBytes = 16384;
    dsbd.lpwfxFormat = &wfx;

    if (((PFN_DS_CreateSoundBuffer)ds->lpVtbl[3])(ds, &dsbd, (void**)&g_bgm_buf, NULL) != 0 || !g_bgm_buf) {
        return 12;
    }

    /* Test 2-part wrap-around Lock crossing buffer end (12288 + 8192 = 4096 + 4096) */
    void *p1 = NULL, *p2 = NULL;
    DWORD b1 = 0, b2 = 0;
    if (((PFN_DSB_Lock)g_bgm_buf->lpVtbl[11])(g_bgm_buf, 12288, 8192, &p1, &b1, &p2, &b2, 0) != 0) return 13;
    if (b1 != 4096 || b2 != 4096 || !p1 || !p2) {
        printf("FAIL_WRAP_LOCK b1=%lu b2=%lu\n", (unsigned long)b1, (unsigned long)b2);
        return 14;
    }
    fill_pcm_pattern(p1, b1, 8000);
    fill_pcm_pattern(p2, b2, 8000);
    ((PFN_DSB_Unlock)g_bgm_buf->lpVtbl[19])(g_bgm_buf, p1, b1, p2, b2);

    /* Query IDirectSoundNotify & register positions */
    FakeComObj* notify = NULL;
    if (((PFN_DSB_QueryInterface)g_bgm_buf->lpVtbl[0])(g_bgm_buf, &kIidIDirectSoundNotify, (void**)&notify) != 0 || !notify) {
        return 15;
    }
    g_notify_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    DSBPOSITIONNOTIFY_MIN notifs[2] = {
        {4096, g_notify_event},
        {12288, g_notify_event},
    };
    if (((PFN_DSN_SetNotificationPositions)notify->lpVtbl[3])(notify, 2, notifs) != 0) return 16;

    DWORD worker_tid = 0;
    HANDLE hThread = CreateThread(NULL, 0, BgmStreamThread, NULL, 0, &worker_tid);
    if (!hThread) return 17;

    ((PFN_DSB_SetVolume)g_bgm_buf->lpVtbl[15])(g_bgm_buf, -300);
    ((PFN_DSB_Play)g_bgm_buf->lpVtbl[12])(g_bgm_buf, 0, 0, 1 /* DSBPLAY_LOOPING */);

    /* Secondary 22050Hz mono SE + DuplicateSoundBuffer + Retrigger */
    WAVEFORMATEX_MIN wfx_se = {1, 1, 22050, 44100, 2, 16, 0};
    DSBUFFERDESC_MIN dsbd_se = {sizeof(DSBUFFERDESC_MIN), 0xE0U, 4410, 0, &wfx_se};
    FakeComObj* se1 = NULL;
    FakeComObj* se2 = NULL;
    ((PFN_DS_CreateSoundBuffer)ds->lpVtbl[3])(ds, &dsbd_se, (void**)&se1, NULL);
    if (se1 && ((PFN_DSB_Lock)se1->lpVtbl[11])(se1, 0, 4410, &p1, &b1, &p2, &b2, 0) == 0 && p1) {
        fill_pcm_pattern(p1, b1, 24000);
        ((PFN_DSB_Unlock)se1->lpVtbl[19])(se1, p1, b1, p2, b2);
        ((PFN_DSB_SetVolume)se1->lpVtbl[15])(se1, -600);
        ((PFN_DSB_SetPan)se1->lpVtbl[16])(se1, -1000);
        ((PFN_DSB_SetFrequency)se1->lpVtbl[17])(se1, 22050);
    }
    ((PFN_DS_DuplicateSoundBuffer)ds->lpVtbl[5])(ds, se1, (void**)&se2);
    if (se2) {
        ((PFN_DSB_SetVolume)se2->lpVtbl[15])(se2, -300);
        ((PFN_DSB_SetPan)se2->lpVtbl[16])(se2, 1000);
        ((PFN_DSB_Play)se2->lpVtbl[12])(se2, 0, 0, 0);
    }

    DWORD last_play = 0, last_write = 0;
    for (int f = 0; f < 25; ++f) {
        if (se1 && (f == 2 || f == 10)) {
            ((PFN_DSB_Stop)se1->lpVtbl[18])(se1);
            ((PFN_DSB_SetCurrentPosition)se1->lpVtbl[13])(se1, 0);
            ((PFN_DSB_Play)se1->lpVtbl[12])(se1, 0, 0, 0);
        }
        fnPresent(dev, NULL, NULL, NULL, NULL);
        ((PFN_DSB_GetCurrentPosition)g_bgm_buf->lpVtbl[4])(g_bgm_buf, &last_play, &last_write);
        if ((last_play % 4) != 0 || (last_write % 4) != 0) {
            printf("FAIL_ALIGN play=%lu write=%lu\n", (unsigned long)last_play, (unsigned long)last_write);
            return 18;
        }
    }

    /* Test DSBLOCK_FROMWRITECURSOR lock */
    if (((PFN_DSB_Lock)g_bgm_buf->lpVtbl[11])(g_bgm_buf, 0, 512, &p1, &b1, &p2, &b2, 1 /* DSBLOCK_FROMWRITECURSOR */) != 0) {
        return 19;
    }
    ((PFN_DSB_Unlock)g_bgm_buf->lpVtbl[19])(g_bgm_buf, p1, b1, p2, b2);

    PostThreadMessageA(worker_tid, WM_QUIT, 0, 0);
    WaitForSingleObject(hThread, 2000);

    printf("D3D8_TEX_AUDIO_OK refills=%ld play_pos=%lu write_pos=%lu\n",
           (long)g_refill_count, (unsigned long)last_play, (unsigned long)last_write);
    fflush(stdout);
    ExitProcess(0);
    return 0;
}
