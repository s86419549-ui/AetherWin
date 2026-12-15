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

typedef struct Vertex2DUV {
    float x, y, z, rhw;
    DWORD diffuse;
    float u, v;
} Vertex2DUV;

typedef void* (WINAPI *PFN_Direct3DCreate8)(UINT);
typedef HRESULT (WINAPI *PFN_CreateDevice8)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
typedef HRESULT (WINAPI *PFN_Present8)(void*, const void*, const void*, HWND, const void*);
typedef HRESULT (WINAPI *PFN_CreateTexture8)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CreateVertexBuffer8)(void*, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CreateIndexBuffer8)(void*, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CreateRenderTarget8)(void*, UINT, UINT, DWORD, DWORD, BOOL, void**);
typedef HRESULT (WINAPI *PFN_CreateImageSurface8)(void*, UINT, UINT, DWORD, void**);
typedef HRESULT (WINAPI *PFN_CopyRects8)(void*, void*, const RECT*, UINT, void*, const POINT*);
typedef HRESULT (WINAPI *PFN_UpdateTexture8)(void*, void*, void*);
typedef HRESULT (WINAPI *PFN_SetRenderTarget8)(void*, void*, void*);
typedef HRESULT (WINAPI *PFN_BeginEndScene8)(void*);
typedef HRESULT (WINAPI *PFN_Clear8)(void*, DWORD, const RECT*, DWORD, DWORD, float, DWORD);
typedef HRESULT (WINAPI *PFN_SetTransform8)(void*, DWORD, const float*);
typedef HRESULT (WINAPI *PFN_SetViewport8)(void*, const D3DVIEWPORT8_MIN*);
typedef HRESULT (WINAPI *PFN_SetMaterial8)(void*, const void*);
typedef HRESULT (WINAPI *PFN_SetLight8)(void*, DWORD, const void*);
typedef HRESULT (WINAPI *PFN_LightEnable8)(void*, DWORD, BOOL);
typedef HRESULT (WINAPI *PFN_SetRenderState8)(void*, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_SetTexture8)(void*, DWORD, void*);
typedef HRESULT (WINAPI *PFN_SetTSS8)(void*, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *PFN_DrawPrimitive8)(void*, DWORD, UINT, UINT);
typedef HRESULT (WINAPI *PFN_DrawIndexedPrimitive8)(void*, DWORD, UINT, UINT, UINT, UINT);
typedef HRESULT (WINAPI *PFN_DrawPrimitiveUP8)(void*, DWORD, UINT, const void*, UINT);
typedef HRESULT (WINAPI *PFN_DrawIndexedPrimitiveUP8)(void*, DWORD, UINT, UINT, UINT, const void*, DWORD, const void*, UINT);
typedef HRESULT (WINAPI *PFN_SetVertexShader8)(void*, DWORD);
typedef HRESULT (WINAPI *PFN_SetStreamSource8)(void*, UINT, void*, UINT);
typedef HRESULT (WINAPI *PFN_SetIndices8)(void*, void*, UINT);

typedef HRESULT (WINAPI *PFN_TexGetSurfaceLevel)(void*, UINT, void**);
typedef HRESULT (WINAPI *PFN_TexLockRect)(void*, UINT, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_TexUnlockRect)(void*, UINT);
typedef HRESULT (WINAPI *PFN_SurfLockRect)(void*, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_SurfUnlockRect)(void*);
typedef HRESULT (WINAPI *PFN_BufLock)(void*, UINT, UINT, BYTE**, DWORD);
typedef HRESULT (WINAPI *PFN_BufUnlock)(void*);

#define FVF_2D_UV (0x0004 | 0x0040 | 0x0100)
#define FVF_3D_UV (0x0002 | 0x0040 | 0x0100)

static DWORD float_bits(float f) {
    DWORD u = 0;
    memcpy(&u, &f, 4);
    return u;
}

static void make_identity(float m[16]) {
    memset(m, 0, sizeof(float) * 16);
    m[0] = 1.0f; m[5] = 1.0f; m[10] = 1.0f; m[15] = 1.0f;
}

int main(void) {
    HMODULE d3d8_mod = LoadLibraryA("d3d8.dll");
    if (!d3d8_mod) return 10;
    PFN_Direct3DCreate8 pD3DCreate8 = (PFN_Direct3DCreate8)GetProcAddress(d3d8_mod, "Direct3DCreate8");
    if (!pD3DCreate8) return 11;

    FakeComObj* d3d8 = (FakeComObj*)pD3DCreate8(220);
    if (!d3d8) return 12;

    D3DPRESENT_PARAMETERS_MIN pp;
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.BackBufferFormat = 22;
    pp.BackBufferCount = 1;
    pp.Windowed = TRUE;

    FakeComObj* dev = NULL;
    PFN_CreateDevice8 create_dev = (PFN_CreateDevice8)d3d8->lpVtbl[15];
    if (FAILED(create_dev(d3d8, 0, 1, NULL, 0x20, &pp, (void**)&dev)) || !dev) return 13;

    PFN_CreateTexture8 create_tex = (PFN_CreateTexture8)dev->lpVtbl[20];
    PFN_CreateVertexBuffer8 create_vb = (PFN_CreateVertexBuffer8)dev->lpVtbl[23];
    PFN_CreateIndexBuffer8 create_ib = (PFN_CreateIndexBuffer8)dev->lpVtbl[24];
    PFN_CreateRenderTarget8 create_rt = (PFN_CreateRenderTarget8)dev->lpVtbl[25];
    PFN_CreateImageSurface8 create_img = (PFN_CreateImageSurface8)dev->lpVtbl[27];
    PFN_CopyRects8 copy_rects = (PFN_CopyRects8)dev->lpVtbl[28];
    PFN_UpdateTexture8 update_tex = (PFN_UpdateTexture8)dev->lpVtbl[29];
    PFN_SetRenderTarget8 set_rt = (PFN_SetRenderTarget8)dev->lpVtbl[31];
    PFN_BeginEndScene8 begin_scene = (PFN_BeginEndScene8)dev->lpVtbl[34];
    PFN_BeginEndScene8 end_scene = (PFN_BeginEndScene8)dev->lpVtbl[35];
    PFN_Clear8 clear_fn = (PFN_Clear8)dev->lpVtbl[36];
    PFN_SetTransform8 set_xf = (PFN_SetTransform8)dev->lpVtbl[37];
    PFN_SetViewport8 set_vp = (PFN_SetViewport8)dev->lpVtbl[40];
    PFN_SetMaterial8 set_mat = (PFN_SetMaterial8)dev->lpVtbl[42];
    PFN_SetLight8 set_light = (PFN_SetLight8)dev->lpVtbl[44];
    PFN_LightEnable8 light_enable = (PFN_LightEnable8)dev->lpVtbl[46];
    PFN_SetRenderState8 set_rs = (PFN_SetRenderState8)dev->lpVtbl[50];
    PFN_SetTexture8 set_tex = (PFN_SetTexture8)dev->lpVtbl[61];
    PFN_SetTSS8 set_tss = (PFN_SetTSS8)dev->lpVtbl[63];
    PFN_DrawPrimitive8 draw_prim = (PFN_DrawPrimitive8)dev->lpVtbl[70];
    PFN_DrawIndexedPrimitive8 draw_ip = (PFN_DrawIndexedPrimitive8)dev->lpVtbl[71];
    PFN_DrawPrimitiveUP8 draw_up = (PFN_DrawPrimitiveUP8)dev->lpVtbl[72];
    PFN_DrawIndexedPrimitiveUP8 draw_iup = (PFN_DrawIndexedPrimitiveUP8)dev->lpVtbl[73];
    PFN_SetVertexShader8 set_vs = (PFN_SetVertexShader8)dev->lpVtbl[76];
    PFN_SetStreamSource8 set_stream = (PFN_SetStreamSource8)dev->lpVtbl[83];
    PFN_SetIndices8 set_indices = (PFN_SetIndices8)dev->lpVtbl[85];
    PFN_Present8 present_fn = (PFN_Present8)dev->lpVtbl[15];

    /* Create tex0 (64x64 A8R8G8B8), src_tex, img_surf, rt_surf, VB, IB */
    FakeComObj* tex0 = NULL;
    FakeComObj* tex_src = NULL;
    create_tex(dev, 64, 64, 1, 0, 21, 0, (void**)&tex0);
    create_tex(dev, 64, 64, 1, 0, 21, 2, (void**)&tex_src);
    if (!tex0 || !tex_src) return 14;

    D3DLOCKED_RECT_MIN lr;
    if (SUCCEEDED(((PFN_TexLockRect)tex0->lpVtbl[16])(tex0, 0, &lr, NULL, 0))) {
        memset(lr.pBits, 0xFF, 64 * 64 * 4);
        ((PFN_TexUnlockRect)tex0->lpVtbl[17])(tex0, 0);
    }
    if (SUCCEEDED(((PFN_TexLockRect)tex_src->lpVtbl[16])(tex_src, 0, &lr, NULL, 0))) {
        memset(lr.pBits, 0x80, 64 * 64 * 4);
        ((PFN_TexUnlockRect)tex_src->lpVtbl[17])(tex_src, 0);
    }

    FakeComObj* img_surf = NULL;
    create_img(dev, 32, 32, 26, (void**)&img_surf); /* A4R4G4B4 */
    if (img_surf && SUCCEEDED(((PFN_SurfLockRect)img_surf->lpVtbl[9])(img_surf, &lr, NULL, 0))) {
        memset(lr.pBits, 0xFF, 32 * 32 * 2);
        ((PFN_SurfUnlockRect)img_surf->lpVtbl[10])(img_surf);
    }
    FakeComObj* tex0_surf = NULL;
    ((PFN_TexGetSurfaceLevel)tex0->lpVtbl[15])(tex0, 0, (void**)&tex0_surf);

    FakeComObj* rt_surf = NULL;
    create_rt(dev, 128, 128, 21, 0, FALSE, (void**)&rt_surf);

    Vertex3D vb_verts[4] = {
        {-1.0f,  1.0f, 0.0f, 0xFF112233U, 0.0f, 0.0f},
        { 1.0f,  1.0f, 0.0f, 0xFF445566U, 1.0f, 0.0f},
        { 1.0f, -1.0f, 0.0f, 0xFF778899U, 1.0f, 1.0f},
        {-1.0f, -1.0f, 0.0f, 0xFFAABBCCU, 0.0f, 1.0f},
    };
    uint16_t ib_data[6] = {0, 1, 2, 0, 2, 3};

    FakeComObj* vb = NULL;
    FakeComObj* ib = NULL;
    create_vb(dev, sizeof(vb_verts), 0, FVF_3D_UV, 0, (void**)&vb);
    create_ib(dev, sizeof(ib_data), 0, 101, 0, (void**)&ib);
    if (!vb || !ib) return 15;

    BYTE* pData = NULL;
    if (SUCCEEDED(((PFN_BufLock)vb->lpVtbl[11])(vb, 0, sizeof(vb_verts), &pData, 0)) && pData) {
        memcpy(pData, vb_verts, sizeof(vb_verts));
        ((PFN_BufUnlock)vb->lpVtbl[12])(vb);
    }
    if (SUCCEEDED(((PFN_BufLock)ib->lpVtbl[11])(ib, 0, sizeof(ib_data), &pData, 0)) && pData) {
        memcpy(pData, ib_data, sizeof(ib_data));
        ((PFN_BufUnlock)ib->lpVtbl[12])(ib);
    }

    Vertex2DUV quad_2d[4] = {
        {10.0f, 20.0f, 0.5f, 1.0f, 0xFF00FF00U, 0.0f, 0.0f},
        {110.0f, 20.0f, 0.5f, 1.0f, 0xFF00FF00U, 1.0f, 0.0f},
        {10.0f, 120.0f, 0.5f, 1.0f, 0xFF00FF00U, 0.0f, 1.0f},
        {110.0f, 120.0f, 0.5f, 1.0f, 0xFF00FF00U, 1.0f, 1.0f},
    };

    /* Frame 1: pure 2D RHW (must NOT trigger auto 3D dump) */
    clear_fn(dev, 0, NULL, 3, 0xFF000000U, 1.0f, 0);
    begin_scene(dev);
    set_tex(dev, 0, tex0);
    set_vs(dev, FVF_2D_UV);
    draw_up(dev, 5, 2, quad_2d, sizeof(Vertex2DUV));
    end_scene(dev);
    present_fn(dev, NULL, NULL, NULL, NULL);

    /* Frame 2: First 3D XYZ frame (must trigger AUTO_FIRST_3D_XYZ and include prior commands of this frame) */
    {
        D3DVIEWPORT8_MIN vp = {32, 16, 384, 448, 0.0f, 1.0f};
        float world[16], view[16], proj[16], texm[16];
        RECT clear_rc = {32, 16, 416, 464};
        RECT copy_rc = {0, 0, 32, 32};
        POINT copy_pt = {0, 0};
        BYTE mat_buf[68];
        BYTE light_buf[104];

        set_vp(dev, &vp);
        make_identity(world); world[12] = 2.0f;
        make_identity(view);  view[14] = 10.0f;
        make_identity(proj);  proj[0] = 1.0f; proj[5] = 1.0f; proj[10] = 100.0f / 99.0f; proj[11] = 1.0f; proj[14] = -100.0f / 99.0f; proj[15] = 0.0f;
        make_identity(texm);  texm[12] = 0.25f;
        set_xf(dev, 256, world);
        set_xf(dev, 2, view);
        set_xf(dev, 3, proj);
        set_xf(dev, 16, texm);

        clear_fn(dev, 1, &clear_rc, 3, 0xFF102030U, 1.0f, 0);

        /* Second LockRect write on tex0 + CopyRects + UpdateTexture + SetRenderTarget */
        if (SUCCEEDED(((PFN_TexLockRect)tex0->lpVtbl[16])(tex0, 0, &lr, NULL, 0))) {
            ((PFN_TexUnlockRect)tex0->lpVtbl[17])(tex0, 0);
        }
        if (img_surf && tex0_surf) {
            copy_rects(dev, img_surf, &copy_rc, 1, tex0_surf, &copy_pt);
        }
        update_tex(dev, tex_src, tex0);
        if (rt_surf) {
            set_rt(dev, rt_surf, NULL);
        }

        memset(mat_buf, 0, sizeof(mat_buf));
        memset(light_buf, 0, sizeof(light_buf));
        set_mat(dev, mat_buf);
        set_mat(dev, mat_buf); /* call twice to test deduplication */
        set_light(dev, 0, light_buf);
        light_enable(dev, 0, TRUE);

        set_rs(dev, 7, 1);    /* ZENABLE */
        set_rs(dev, 14, 1);   /* ZWRITEENABLE */
        set_rs(dev, 23, 4);   /* ZFUNC = LESSEQUAL */
        set_rs(dev, 22, 2);   /* CULLMODE = CW */
        set_rs(dev, 27, 1);   /* ALPHABLENDENABLE */
        set_rs(dev, 19, 5);   /* SRCBLEND = SRCALPHA */
        set_rs(dev, 20, 6);   /* DESTBLEND = INVSRCALPHA */
        set_rs(dev, 171, 1);  /* BLENDOP = ADD */
        set_rs(dev, 15, 1);   /* ALPHATESTENABLE */
        set_rs(dev, 24, 16);  /* ALPHAREF */
        set_rs(dev, 25, 5);   /* ALPHAFUNC = GREATER */
        set_rs(dev, 137, 0);  /* LIGHTING = FALSE */
        set_rs(dev, 28, 1);   /* FOGENABLE */
        set_rs(dev, 34, 0x00112233U);
        set_rs(dev, 36, float_bits(5.0f));
        set_rs(dev, 37, float_bits(50.0f));
        set_rs(dev, 60, 0x80AABBCCU); /* TEXTUREFACTOR */

        set_tss(dev, 0, 1, 4);  /* COLOROP = MODULATE */
        set_tss(dev, 0, 2, 2);  /* COLORARG1 = TEXTURE */
        set_tss(dev, 0, 3, 0);  /* COLORARG2 = DIFFUSE */
        set_tss(dev, 0, 4, 2);  /* ALPHAOP = SELECTARG1 */
        set_tss(dev, 0, 5, 2);  /* ALPHAARG1 = TEXTURE */
        set_tss(dev, 0, 13, 3); /* ADDRESSU = CLAMP */
        set_tss(dev, 0, 14, 3); /* ADDRESSV = CLAMP */

        begin_scene(dev);
        set_tex(dev, 0, tex0);
        set_vs(dev, FVF_2D_UV);
        draw_up(dev, 5, 2, quad_2d, sizeof(Vertex2DUV)); /* 1 RHW draw */

        set_vs(dev, FVF_3D_UV);
        set_stream(dev, 0, vb, sizeof(Vertex3D));
        set_indices(dev, ib, 0);
        draw_prim(dev, 4, 0, 1);               /* 3D DrawPrimitive */
        draw_ip(dev, 4, 0, 4, 0, 2);           /* 3D DrawIndexedPrimitive */
        draw_iup(dev, 4, 0, 4, 2, ib_data, 101, vb_verts, sizeof(Vertex3D)); /* 3D DrawIndexedPrimitiveUP */
        end_scene(dev);
        present_fn(dev, NULL, NULL, NULL, NULL);
    }

    /* Frame 3: 3D draw with < 20 textures (must NOT dump) */
    clear_fn(dev, 0, NULL, 3, 0xFF000000U, 1.0f, 0);
    begin_scene(dev);
    set_vs(dev, FVF_3D_UV);
    draw_up(dev, 4, 1, vb_verts, sizeof(Vertex3D));
    end_scene(dev);
    present_fn(dev, NULL, NULL, NULL, NULL);

    /* Create 18 more textures -> ActiveTextures reaches 20 -> Frame 4 triggers AUTO_ACTIVE_TEXTURES_GE_20 */
    for (int i = 0; i < 18; ++i) {
        FakeComObj* t = NULL;
        create_tex(dev, 16, 16, 1, 0, 21, 0, (void**)&t);
    }
    clear_fn(dev, 0, NULL, 3, 0xFF000000U, 1.0f, 0);
    begin_scene(dev);
    set_tex(dev, 0, NULL);
    set_vs(dev, FVF_3D_UV);
    draw_up(dev, 4, 1, vb_verts, sizeof(Vertex3D));
    end_scene(dev);
    present_fn(dev, NULL, NULL, NULL, NULL);

    /* Frames 5, 6, 7: Frame 6 will be triggered manually by test_runner */
    for (int f = 5; f <= 7; ++f) {
        clear_fn(dev, 0, NULL, 3, 0xFF000000U, 1.0f, 0);
        begin_scene(dev);
        set_tex(dev, 0, tex0);
        set_vs(dev, FVF_2D_UV);
        draw_up(dev, 5, 2, quad_2d, sizeof(Vertex2DUV));
        end_scene(dev);
        present_fn(dev, NULL, NULL, NULL, NULL);
    }

    printf("D3D8_FRAME_DUMP_OK\n");
    fflush(stdout);
    ExitProcess(0);
    return 0;
}
