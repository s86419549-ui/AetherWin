#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#define DIRECTINPUT_VERSION 0x0800

#include <windows.h>
#include <mmsystem.h>
#include <d3d9.h>
#include <dsound.h>
#include <dinput.h>
#include <xinput.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct Vertex2D {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
} Vertex2D;

#define FVF_2D (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)

static LRESULT CALLBACK GameWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void FillQuad(Vertex2D v[4], float x, float y, float w, float h, DWORD col) {
    v[0].x = x;     v[0].y = y;     v[0].z = 0.0f; v[0].rhw = 1.0f; v[0].color = col; v[0].u = 0.0f; v[0].v = 0.0f;
    v[1].x = x + w; v[1].y = y;     v[1].z = 0.0f; v[1].rhw = 1.0f; v[1].color = col; v[1].u = 1.0f; v[1].v = 0.0f;
    v[2].x = x;     v[2].y = y + h; v[2].z = 0.0f; v[2].rhw = 1.0f; v[2].color = col; v[2].u = 0.0f; v[2].v = 1.0f;
    v[3].x = x + w; v[3].y = y + h; v[3].z = 0.0f; v[3].rhw = 1.0f; v[3].color = col; v[3].u = 1.0f; v[3].v = 1.0f;
}

int main(void) {
    WNDCLASSEXA wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = GameWndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "MiniDanmakuClass";
    RegisterClassExA(&wc);

    HWND hwnd = CreateWindowExA(0, "MiniDanmakuClass", "Mini Danmaku D3D9",
                                WS_OVERLAPPEDWINDOW, 0, 0, 640, 480, NULL, NULL, wc.hInstance, NULL);
    if (!hwnd) return 1;

    /* 1. D3D9 + 32x32 Texture */
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) return 2;

    D3DPRESENT_PARAMETERS pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = hwnd;
    pp.Windowed = TRUE;

    IDirect3DDevice9* dev = NULL;
    if (FAILED(IDirect3D9_CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                       D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev)) || !dev) {
        return 3;
    }

    IDirect3DTexture9* tex = NULL;
    if (FAILED(IDirect3DDevice9_CreateTexture(dev, 32, 32, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, NULL)) || !tex) {
        return 4;
    }
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(IDirect3DTexture9_LockRect(tex, 0, &lr, NULL, 0))) {
        for (int y = 0; y < 32; ++y) {
            DWORD* row = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
            for (int x = 0; x < 32; ++x) {
                row[x] = 0xFFFFFFFF;
            }
        }
        IDirect3DTexture9_UnlockRect(tex, 0);
    }

    /* 2. DirectSound8 440Hz Sine Wave */
    IDirectSound8* ds = NULL;
    if (FAILED(DirectSoundCreate8(NULL, &ds, NULL)) || !ds) return 5;
    IDirectSound8_SetCooperativeLevel(ds, hwnd, DSSCL_PRIORITY);

    WAVEFORMATEX wfx;
    memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = 44100;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 2;
    wfx.nAvgBytesPerSec = 44100 * 2;

    DSBUFFERDESC dsbd;
    memset(&dsbd, 0, sizeof(dsbd));
    dsbd.dwSize = sizeof(dsbd);
    dsbd.dwFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_GLOBALFOCUS;
    dsbd.dwBufferBytes = 44100 * 2;  /* 1 second ring buffer */
    dsbd.lpwfxFormat = &wfx;

    IDirectSoundBuffer* dsbuf = NULL;
    if (FAILED(IDirectSound8_CreateSoundBuffer(ds, &dsbd, &dsbuf, NULL)) || !dsbuf) return 6;

    void* p1 = NULL;
    void* p2 = NULL;
    DWORD b1 = 0, b2 = 0;
    if (SUCCEEDED(IDirectSoundBuffer_Lock(dsbuf, 0, dsbd.dwBufferBytes, &p1, &b1, &p2, &b2, 0)) && p1) {
        short* samples = (short*)p1;
        DWORD count = b1 / 2;
        for (DWORD i = 0; i < count; ++i) {
            double t = (double)i / 44100.0;
            samples[i] = (short)(sin(2.0 * 3.14159265358979 * 440.0 * t) * 16000.0);
        }
        IDirectSoundBuffer_Unlock(dsbuf, p1, b1, p2, b2);
    }
    IDirectSoundBuffer_Play(dsbuf, 0, 0, DSBPLAY_LOOPING);

    /* 3. DirectInput8 Keyboard + Joystick */
    IDirectInput8A* di = NULL;
    if (FAILED(DirectInput8Create(wc.hInstance, DIRECTINPUT_VERSION, &IID_IDirectInput8A, (void**)&di, NULL)) || !di) {
        return 7;
    }
    IDirectInputDevice8A* di_kbd = NULL;
    di->lpVtbl->CreateDevice(di, &GUID_SysKeyboard, &di_kbd, NULL);
    if (di_kbd) {
        di_kbd->lpVtbl->SetDataFormat(di_kbd, &c_dfDIKeyboard);
        di_kbd->lpVtbl->SetCooperativeLevel(di_kbd, hwnd, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
        di_kbd->lpVtbl->Acquire(di_kbd);
    }
    IDirectInputDevice8A* di_joy = NULL;
    di->lpVtbl->CreateDevice(di, &GUID_Joystick, &di_joy, NULL);
    if (di_joy) {
        di_joy->lpVtbl->SetDataFormat(di_joy, &c_dfDIJoystick);
        di_joy->lpVtbl->Acquire(di_joy);
    }

    /* 4. 60-frame game loop */
    float player_x = 320.0f;
    float player_y = 400.0f;
    int shots = 0;
    DWORD max_joy_x = 0;
    WORD seen_xinput_btn = 0;

    for (int frame = 0; frame < 60; ++frame) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }

        BYTE dik_keys[256];
        memset(dik_keys, 0, sizeof(dik_keys));
        if (di_kbd) {
            di_kbd->lpVtbl->Poll(di_kbd);
            di_kbd->lpVtbl->GetDeviceState(di_kbd, sizeof(dik_keys), dik_keys);
        }

        DIJOYSTATE jstate;
        memset(&jstate, 0, sizeof(jstate));
        if (di_joy) {
            di_joy->lpVtbl->Poll(di_joy);
            di_joy->lpVtbl->GetDeviceState(di_joy, sizeof(jstate), &jstate);
        }

        XINPUT_STATE xst;
        memset(&xst, 0, sizeof(xst));
        if (XInputGetState(0, &xst) == ERROR_SUCCESS) {
            seen_xinput_btn |= xst.Gamepad.wButtons;
        }

        JOYINFOEX jex;
        memset(&jex, 0, sizeof(jex));
        jex.dwSize = sizeof(jex);
        jex.dwFlags = JOY_RETURNALL;
        if (joyGetPosEx(0, &jex) == JOYERR_NOERROR) {
            if (jex.dwXpos > max_joy_x) max_joy_x = jex.dwXpos;
        }

        if (dik_keys[DIK_RIGHT] & 0x80) {
            player_x += 4.0f;
        }
        if (dik_keys[DIK_Z] & 0x80) {
            ++shots;
        }

        if (frame == 30) {
            XINPUT_VIBRATION vib;
            vib.wLeftMotorSpeed = 32768;
            vib.wRightMotorSpeed = 16384;
            XInputSetState(0, &vib);
        }

        IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 16, 16, 48), 1.0f, 0);
        IDirect3DDevice9_BeginScene(dev);
        IDirect3DDevice9_SetFVF(dev, FVF_2D);
        IDirect3DDevice9_SetTexture(dev, 0, (IDirect3DBaseTexture9*)tex);

        /* Player sprite: AlphaBlend (SRCALPHA / INVSRCALPHA) */
        IDirect3DDevice9_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE);
        IDirect3DDevice9_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        IDirect3DDevice9_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        Vertex2D pv[4];
        FillQuad(pv, player_x - 16.0f, player_y - 16.0f, 32.0f, 32.0f, D3DCOLOR_ARGB(255, 255, 64, 64));
        IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, pv, sizeof(Vertex2D));

        /* Bullet sprite: Additive (SRCALPHA / ONE) */
        IDirect3DDevice9_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        IDirect3DDevice9_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_ONE);
        Vertex2D bv[4];
        FillQuad(bv, player_x - 8.0f, player_y - 40.0f - (float)frame, 16.0f, 16.0f, D3DCOLOR_ARGB(200, 128, 220, 255));
        IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, bv, sizeof(Vertex2D));

        IDirect3DDevice9_EndScene(dev);
        IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
    }

    printf("DANMAKU_DONE player_x=%.1f shots=%d joy_x=%lu xinput_btn=%u\n",
           player_x, shots, (unsigned long)max_joy_x, (unsigned)seen_xinput_btn);

    IDirectSoundBuffer_Stop(dsbuf);
    IDirectSoundBuffer_Release(dsbuf);
    IDirectSound8_Release(ds);
    if (di_kbd) di_kbd->lpVtbl->Release(di_kbd);
    if (di_joy) di_joy->lpVtbl->Release(di_joy);
    di->lpVtbl->Release(di);
    IDirect3DTexture9_Release(tex);
    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    return 0;
}
