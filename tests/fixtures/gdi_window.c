#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

static int g_wm_create_received = 0;
static int g_pos_x = 100;
static int g_pos_y = 100;
static int g_got_right = 0;
static int g_got_click = 0;

static LRESULT CALLBACK TestWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            g_wm_create_received = 1;
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_RIGHT) {
                g_pos_x += 32;
                g_got_right = 1;
            }
            return 0;
        case WM_LBUTTONDOWN:
            g_pos_y += 16;
            g_got_click = 1;
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcA(hwnd, msg, wParam, lParam);
    }
}

int main(void) {
    WNDCLASSEXA wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TestWndProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "AetherWinGdiTest";
    if (!RegisterClassExA(&wc)) {
        return 1;
    }

    HWND hwnd = CreateWindowExA(
        0, "AetherWinGdiTest", "GDI Test", WS_OVERLAPPEDWINDOW,
        0, 0, 640, 480, NULL, NULL, wc.hInstance, NULL);
    if (!hwnd || !g_wm_create_received) {
        printf("WM_CREATE_FAILED hwnd=%p create=%d\n", hwnd, g_wm_create_received);
        return 2;
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    HDC wnd_dc = GetDC(hwnd);
    HDC mem_dc = CreateCompatibleDC(wnd_dc);

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = 640;
    bmi.bmiHeader.biHeight = -480;  /* top-down DIB */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    DWORD* pixels = NULL;
    HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, (void**)&pixels, NULL, 0);
    if (!dib || !pixels) {
        return 3;
    }
    SelectObject(mem_dc, dib);

    /* Frame 1: draw red pixel block around (100, 100) and BitBlt */
    memset(pixels, 0, 640 * 480 * 4);
    pixels[g_pos_y * 640 + g_pos_x] = 0x00FF0000;  /* BGRA red */
    BitBlt(wnd_dc, 0, 0, 640, 480, mem_dc, 0, 0, SRCCOPY);

    /* Pump messages for up to 10 frames until both VK_RIGHT and LBUTTONDOWN arrive */
    int running = 1;
    for (int frame = 0; frame < 10 && running; ++frame) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = 0;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (g_got_right && g_got_click) {
            memset(pixels, 0, 640 * 480 * 4);
            pixels[g_pos_y * 640 + g_pos_x] = 0x00FF0000;
            BitBlt(wnd_dc, 0, 0, 640, 480, mem_dc, 0, 0, SRCCOPY);
            PostQuitMessage(0);
            break;
        }
    }

    printf("GDI_DONE create=%d pos=(%d,%d)\n", g_wm_create_received, g_pos_x, g_pos_y);

    DeleteObject(dib);
    DeleteDC(mem_dc);
    ReleaseDC(hwnd, wnd_dc);
    return (g_wm_create_received && g_got_right && g_got_click) ? 0 : 4;
}
