#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

int main(void) {
    /* 1. Integer + SSE2 floating-point calculations */
    volatile double a = 3.25;
    volatile double b = 1.5;
    double c = sqrt(a * a + b * b);
    int sum = 0;
    for (int i = 1; i <= 10; ++i) {
        sum += i * 3;
    }

    char line1[128];
    int len = snprintf(line1, sizeof(line1), "AetherWin M1 CLI: sum=%d dist=%.6f\n", sum, c);
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line1, (DWORD)len, &written, NULL);

    /* 2. CP932 (Shift-JIS) filename file I/O: "テスト_設定.dat" */
    const char sjis_filename[] = "\x83\x65\x83\x58\x83\x67_\x90\xDD\x92\xE8.dat";
    const char payload[] = "AETHERWIN_CP932_OK_2026";
    HANDLE hFile = CreateFileA(sjis_filename, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        printf("FILE_CREATE_FAIL\n");
        ExitProcess(1);
    }
    DWORD file_written = 0;
    WriteFile(hFile, payload, (DWORD)strlen(payload), &file_written, NULL);
    CloseHandle(hFile);

    hFile = CreateFileA(sjis_filename, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        printf("FILE_OPEN_FAIL\n");
        ExitProcess(2);
    }
    char read_buf[64] = {0};
    DWORD file_read = 0;
    ReadFile(hFile, read_buf, sizeof(read_buf) - 1, &file_read, NULL);
    CloseHandle(hFile);
    printf("CP932_IO=%s (%lu bytes)\n", read_buf, (unsigned long)file_read);

    /* 3. VirtualAlloc + HeapAlloc */
    BYTE* vmem = (BYTE*)VirtualAlloc(NULL, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    DWORD* hmem = (DWORD*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 256);
    if (!vmem || !hmem) {
        printf("MEM_ALLOC_FAIL\n");
        ExitProcess(3);
    }
    vmem[0] = 0xAA;
    vmem[4096] = 0x55;
    hmem[0] = 123456;
    hmem[1] = 654321;
    printf("MEM_OK v0=%02X v4k=%02X h=%lu,%lu\n",
           vmem[0], vmem[4096], (unsigned long)hmem[0], (unsigned long)hmem[1]);
    HeapFree(GetProcessHeap(), 0, hmem);
    VirtualFree(vmem, 0, MEM_RELEASE);

    fflush(stdout);
    ExitProcess(42);
    return 0;
}
