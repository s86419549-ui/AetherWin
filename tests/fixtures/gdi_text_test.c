#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct BITMAPINFO_BITFIELDS {
    BITMAPINFOHEADER bmiHeader;
    DWORD bmiColors[3];
} BITMAPINFO_BITFIELDS;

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

typedef void* (WINAPI *PFN_Direct3DCreate8)(UINT);
typedef HRESULT (WINAPI *PFN_CreateDevice8)(void*, UINT, DWORD, HWND, DWORD, void*, void**);
typedef HRESULT (WINAPI *PFN_CreateTexture8)(void*, UINT, UINT, UINT, DWORD, DWORD, DWORD, void**);
typedef HRESULT (WINAPI *PFN_TexLockRect8)(void*, UINT, D3DLOCKED_RECT_MIN*, const RECT*, DWORD);
typedef HRESULT (WINAPI *PFN_TexUnlockRect8)(void*, UINT);
typedef ULONG (WINAPI *PFN_ComRelease)(void*);

int main(void) {
    /* Shift-JIS (CP932) "霊夢「まったく、春だっていうのに」" */
    const char sjis_dialogue[] =
        "\x97\xEC\x96\xB2\x81\x75\x82\xDC\x82\xC1\x82\xBD\x82\xAD\x81\x41"
        "\x8F\x74\x82\xBE\x82\xC1\x82\xC4\x82\xA2\x82\xA4\x82\xCC\x82\xC9\x81\x76";
    /* Shift-JIS (CP932) "ＭＳ ゴシック" */
    const char sjis_gothic[] = "\x82\x6C\x82\x72 \x83\x53\x83\x56\x83\x62\x83\x4E";

    HDC mem_dc = CreateCompatibleDC(NULL);
    if (!mem_dc) return 1;

    /* Test 1: th07 pattern — 256x32 24bpp top-down CreateDIBSection + TextOutA TRANSPARENT */
    {
        BITMAPINFO bmi;
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = 256;
        bmi.bmiHeader.biHeight = -32; /* top-down */
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 24;
        bmi.bmiHeader.biCompression = BI_RGB;

        BYTE* bits = NULL;
        HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, (void**)&bits, NULL, 0);
        if (!dib || !bits) return 2;
        HGDIOBJ old_bmp = SelectObject(mem_dc, dib);

        HFONT font = CreateFontA(16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 SHIFTJIS_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 DEFAULT_QUALITY, DEFAULT_PITCH, sjis_gothic);
        if (!font) return 3;
        HGDIOBJ old_font = SelectObject(mem_dc, font);

        SetBkMode(mem_dc, TRANSPARENT);
        SetTextColor(mem_dc, RGB(255, 255, 255));
        if (!TextOutA(mem_dc, 4, 2, sjis_dialogue, (int)strlen(sjis_dialogue))) return 4;

        int pitch = ((256 * 24 + 31) / 32) * 4;
        int nonzero_text = 0;
        for (int y = 2; y < 18; ++y) {
            for (int x = 4; x < 256; ++x) {
                BYTE* p = bits + y * pitch + x * 3;
                if (p[0] > 0 || p[1] > 0 || p[2] > 0) ++nonzero_text;
            }
        }
        int nonzero_margin = 0;
        for (int y = 24; y < 32; ++y) {
            for (int x = 0; x < 256; ++x) {
                BYTE* p = bits + y * pitch + x * 3;
                if (p[0] > 0 || p[1] > 0 || p[2] > 0) ++nonzero_margin;
            }
        }

        SelectObject(mem_dc, old_font);
        SelectObject(mem_dc, old_bmp);
        DeleteObject(font);
        DeleteObject(dib);

        if (nonzero_text < 50) {
            printf("FAIL_T1_LOW_PIXELS count=%d\n", nonzero_text);
            return 5;
        }
        if (nonzero_margin != 0) {
            printf("FAIL_T1_MARGIN count=%d\n", nonzero_margin);
            return 6;
        }
    }

    /* Test 2: 32bpp bottom-up + OPAQUE + DrawTextA (DT_CALCRECT + draw + alpha == 0xFF) */
    {
        BITMAPINFO bmi;
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = 256;
        bmi.bmiHeader.biHeight = 48; /* bottom-up */
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        BYTE* bits = NULL;
        HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, (void**)&bits, NULL, 0);
        if (!dib || !bits) return 7;
        HGDIOBJ old_bmp = SelectObject(mem_dc, dib);

        HFONT font = CreateFontA(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                 SHIFTJIS_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 DEFAULT_QUALITY, DEFAULT_PITCH, "MS Gothic");
        HGDIOBJ old_font = SelectObject(mem_dc, font);

        RECT calc_rc = {10, 4, 0, 0};
        int ch = DrawTextA(mem_dc, sjis_dialogue, -1, &calc_rc, DT_CALCRECT | DT_SINGLELINE);
        if (ch <= 0 || calc_rc.right <= 50 || calc_rc.bottom <= 10) {
            printf("FAIL_T2_CALC h=%d r=%ld b=%ld\n", ch, (long)calc_rc.right, (long)calc_rc.bottom);
            return 8;
        }

        SetBkMode(mem_dc, OPAQUE);
        SetBkColor(mem_dc, RGB(16, 32, 64));
        SetTextColor(mem_dc, RGB(255, 220, 128));
        RECT draw_rc = {10, 4, 250, 40};
        DrawTextA(mem_dc, sjis_dialogue, -1, &draw_rc, DT_LEFT | DT_SINGLELINE);

        int pitch = 256 * 4;
        int fg_hits = 0;
        int bg_hits = 0;
        int bad_alpha = 0;
        /* In bottom-up DIB, top-down y in [4..19] maps to memory row (47 - y) in [28..43] */
        for (int y = 4; y < 20; ++y) {
            int mem_y = 47 - y;
            for (int x = 10; x < 180; ++x) {
                BYTE* p = bits + mem_y * pitch + x * 4; /* B, G, R, A */
                if (p[3] != 0xFF) ++bad_alpha;
                if (p[2] > 180 && p[1] > 140) ++fg_hits;
                if (p[0] == 64 && p[1] == 32 && p[2] == 16) ++bg_hits;
            }
        }
        /* Top memory rows [0..10] correspond to bottom-most visual rows [37..47], should be untouched 0 */
        int top_mem_nonzero = 0;
        for (int mem_y = 0; mem_y < 10; ++mem_y) {
            for (int x = 0; x < 256; ++x) {
                BYTE* p = bits + mem_y * pitch + x * 4;
                if (p[0] || p[1] || p[2] || p[3]) ++top_mem_nonzero;
            }
        }

        SelectObject(mem_dc, old_font);
        SelectObject(mem_dc, old_bmp);
        DeleteObject(font);
        DeleteObject(dib);

        if (fg_hits < 20 || bg_hits < 50 || bad_alpha != 0 || top_mem_nonzero != 0) {
            printf("FAIL_T2 fg=%d bg=%d badA=%d top=%d\n", fg_hits, bg_hits, bad_alpha, top_mem_nonzero);
            return 9;
        }
    }

    /* Test 3: 16bpp X1R5G5B5 + ExtTextOutA */
    {
        BITMAPINFO bmi;
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = 128;
        bmi.bmiHeader.biHeight = -24;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 16;
        bmi.bmiHeader.biCompression = BI_RGB;

        BYTE* bits = NULL;
        HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, (void**)&bits, NULL, 0);
        if (!dib || !bits) return 10;
        HGDIOBJ old_bmp = SelectObject(mem_dc, dib);

        SetBkMode(mem_dc, TRANSPARENT);
        SetTextColor(mem_dc, RGB(255, 255, 255));
        RECT clip = {0, 0, 128, 24};
        ExtTextOutA(mem_dc, 2, 2, ETO_CLIPPED, &clip, sjis_dialogue, 8, NULL);

        int nonzero = 0;
        for (int i = 0; i < 128 * 24; ++i) {
            WORD px = ((WORD*)bits)[i];
            if (px != 0) ++nonzero;
        }

        SelectObject(mem_dc, old_bmp);
        DeleteObject(dib);

        if (nonzero < 20) {
            printf("FAIL_T3 nonzero=%d\n", nonzero);
            return 11;
        }
    }

    /* Test 4: GetGlyphOutlineA (GGO_METRICS, GGO_GRAY8_BITMAP for '霊' 0x97EC, GGO_BITMAP for 'A') */
    {
        LOGFONTA lf;
        memset(&lf, 0, sizeof(lf));
        lf.lfHeight = 16;
        lf.lfWeight = FW_NORMAL;
        lf.lfCharSet = SHIFTJIS_CHARSET;
        strcpy(lf.lfFaceName, sjis_gothic);
        HFONT font = CreateFontIndirectA(&lf);
        if (!font) return 12;
        HGDIOBJ old_font = SelectObject(mem_dc, font);

        MAT2 mat;
        memset(&mat, 0, sizeof(mat));
        mat.eM11.value = 1;
        mat.eM22.value = 1;

        GLYPHMETRICS gm;
        memset(&gm, 0, sizeof(gm));
        DWORD met_rc = GetGlyphOutlineA(mem_dc, 0x97EC, GGO_METRICS, &gm, 0, NULL, &mat);
        if (met_rc == GDI_ERROR || gm.gmCellIncX <= 0) return 13;

        DWORD need = GetGlyphOutlineA(mem_dc, 0x97EC, GGO_GRAY8_BITMAP, &gm, 0, NULL, &mat);
        if (need == GDI_ERROR || need == 0 || need > 4096) return 14;
        BYTE gray_buf[4096];
        memset(gray_buf, 0, sizeof(gray_buf));
        DWORD got = GetGlyphOutlineA(mem_dc, 0x97EC, GGO_GRAY8_BITMAP, &gm, need, gray_buf, &mat);
        if (got != need) return 15;
        int gray_nz = 0;
        for (DWORD i = 0; i < got; ++i) {
            if (gray_buf[i] > 64) return 16;
            if (gray_buf[i] > 0) ++gray_nz;
        }
        if (gray_nz < 10) return 17;

        DWORD need1 = GetGlyphOutlineA(mem_dc, 'A', GGO_BITMAP, &gm, 0, NULL, &mat);
        if (need1 == GDI_ERROR || need1 == 0 || need1 > 1024) return 18;
        BYTE bmp_buf[1024];
        memset(bmp_buf, 0, sizeof(bmp_buf));
        DWORD got1 = GetGlyphOutlineA(mem_dc, 'A', GGO_BITMAP, &gm, need1, bmp_buf, &mat);
        if (got1 != need1) return 19;
        int bit_nz = 0;
        for (DWORD i = 0; i < got1; ++i) {
            if (bmp_buf[i] != 0) ++bit_nz;
        }
        if (bit_nz == 0) return 20;

        /* Test 5: GetTextExtentPoint32A & GetTextMetricsA */
        SIZE sz = {0, 0};
        if (!GetTextExtentPoint32A(mem_dc, sjis_dialogue, (int)strlen(sjis_dialogue), &sz) ||
            sz.cx <= 50 || sz.cy <= 8) {
            return 21;
        }
        TEXTMETRICA tm;
        memset(&tm, 0, sizeof(tm));
        if (!GetTextMetricsA(mem_dc, &tm) || tm.tmHeight <= 8 || tm.tmAscent <= 0) {
            return 22;
        }

        SelectObject(mem_dc, old_font);
        DeleteObject(font);
    }

    if (GetDeviceCaps(mem_dc, LOGPIXELSY) != 96) {
        printf("FAIL_LOGPIXELSY\n");
        return 23;
    }

    /* Test 6: th07 exact pattern — 1024x65 16bpp top-down + height=28 + "ＭＳ ゴシック" + NUL-padded count */
    {
        BITMAPINFO bmi;
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = 1024;
        bmi.bmiHeader.biHeight = -65; /* top-down */
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 16;
        bmi.bmiHeader.biCompression = BI_RGB; /* X1R5G5B5 */

        BYTE* bits = NULL;
        HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, (void**)&bits, NULL, 0);
        if (!dib || !bits) return 24;
        HGDIOBJ old_bmp = SelectObject(mem_dc, dib);

        HFONT font = CreateFontA(28, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 SHIFTJIS_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 DEFAULT_QUALITY, DEFAULT_PITCH, sjis_gothic);
        if (!font) return 25;
        HGDIOBJ old_font = SelectObject(mem_dc, font);

        char padded[64];
        memset(padded, 0, sizeof(padded));
        memcpy(padded, sjis_dialogue, strlen(sjis_dialogue));

        SetBkMode(mem_dc, OPAQUE);
        SetBkColor(mem_dc, RGB(0, 0, 0));
        SetTextColor(mem_dc, RGB(255, 255, 255));
        if (!TextOutA(mem_dc, 8, 6, padded, sizeof(padded))) return 26;

        int pitch = ((1024 * 16 + 31) / 32) * 4;
        int nz_text = 0;
        for (int y = 6; y < 39; ++y) {
            WORD* row = (WORD*)(bits + y * pitch);
            for (int x = 8; x < 420; ++x) {
                if (row[x] != 0) ++nz_text;
            }
        }
        int nz_margin = 0;
        for (int y = 50; y < 65; ++y) {
            WORD* row = (WORD*)(bits + y * pitch);
            for (int x = 0; x < 1024; ++x) {
                if (row[x] != 0) ++nz_margin;
            }
        }
        if (nz_text < 100 || nz_margin != 0) {
            printf("FAIL_T6 nz_text=%d nz_margin=%d\n", nz_text, nz_margin);
            return 27;
        }

        /* Test 7: D3D8 A4R4G4B4 dynamic texture multiple LockRect/UnlockRect re-uploads */
        HMODULE d3d8_mod = LoadLibraryA("d3d8.dll");
        if (!d3d8_mod) return 28;
        PFN_Direct3DCreate8 pCreate8 = (PFN_Direct3DCreate8)GetProcAddress(d3d8_mod, "Direct3DCreate8");
        if (!pCreate8) return 29;
        FakeComObj* d3d8 = (FakeComObj*)pCreate8(220);
        if (!d3d8) return 30;

        D3DPRESENT_PARAMETERS_MIN pp;
        memset(&pp, 0, sizeof(pp));
        pp.BackBufferWidth = 640;
        pp.BackBufferHeight = 480;
        pp.Windowed = TRUE;
        pp.SwapEffect = 1;

        FakeComObj* dev = NULL;
        if (((PFN_CreateDevice8)d3d8->lpVtbl[15])(d3d8, 0, 1, NULL, 0x20, &pp, (void**)&dev) != 0 || !dev) {
            return 31;
        }

        FakeComObj* tex = NULL;
        if (((PFN_CreateTexture8)dev->lpVtbl[20])(dev, 256, 64, 1, 0, 26 /* D3DFMT_A4R4G4B4 */, 1, (void**)&tex) != 0 || !tex) {
            return 32;
        }

        D3DLOCKED_RECT_MIN lr;
        /* Lock #1 (full): copy converted 16bpp DIB pixels */
        if (((PFN_TexLockRect8)tex->lpVtbl[16])(tex, 0, &lr, NULL, 0) != 0) return 33;
        for (int y = 0; y < 64; ++y) {
            WORD* src_row = (WORD*)(bits + y * pitch);
            WORD* dst_row = (WORD*)((BYTE*)lr.pBits + y * lr.Pitch);
            for (int x = 0; x < 256; ++x) {
                WORD px = src_row[x];
                WORD r4 = (px >> 11) & 0xFU;
                WORD g4 = (px >> 6) & 0xFU;
                WORD b4 = (px >> 1) & 0xFU;
                dst_row[x] = (px != 0) ? (WORD)(0xF000U | (r4 << 8) | (g4 << 4) | b4) : 0x0000U;
            }
        }
        ((PFN_TexUnlockRect8)tex->lpVtbl[17])(tex, 0);

        /* Lock #2 (sub-rect): opaque magenta 0xFF0F */
        RECT sub = {0, 0, 64, 16};
        if (((PFN_TexLockRect8)tex->lpVtbl[16])(tex, 0, &lr, &sub, 0) != 0) return 34;
        for (int y = 0; y < 16; ++y) {
            WORD* row = (WORD*)((BYTE*)lr.pBits + y * lr.Pitch);
            for (int x = 0; x < 64; ++x) row[x] = 0xFF0FU;
        }
        ((PFN_TexUnlockRect8)tex->lpVtbl[17])(tex, 0);

        /* Lock #3 (full): opaque cyan 0xF0FF at (4,4) and white 0xFFFF at (20,10) */
        if (((PFN_TexLockRect8)tex->lpVtbl[16])(tex, 0, &lr, NULL, 0) != 0) return 35;
        ((WORD*)((BYTE*)lr.pBits + 4 * lr.Pitch))[4] = 0xF0FFU;
        ((WORD*)((BYTE*)lr.pBits + 10 * lr.Pitch))[20] = 0xFFFFU;
        ((PFN_TexUnlockRect8)tex->lpVtbl[17])(tex, 0);

        /* Keep texture alive so host test runner can inspect uploaded RGBA cache */
        SelectObject(mem_dc, old_font);
        SelectObject(mem_dc, old_bmp);
        DeleteObject(font);
        DeleteObject(dib);
    }

    DeleteDC(mem_dc);
    puts("GDI_TEXT_OK");
    fflush(stdout);
    ExitProcess(0);
    return 0;
}
