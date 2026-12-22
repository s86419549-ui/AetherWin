#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct BITMAPINFO_BITFIELDS {
    BITMAPINFOHEADER bmiHeader;
    DWORD bmiColors[3];
} BITMAPINFO_BITFIELDS;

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

    DeleteDC(mem_dc);
    puts("GDI_TEXT_OK");
    fflush(stdout);
    ExitProcess(0);
    return 0;
}
