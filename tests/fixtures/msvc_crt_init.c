#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef UINT (WINAPI *PFN_SetHandleCount)(UINT);
typedef LPCH (WINAPI *PFN_GetEnvironmentStringsA)(void);
typedef LONG (WINAPI *PFN_InterlockedIncDec)(LONG volatile*);
typedef LONG (WINAPI *PFN_InterlockedExchange)(LONG volatile*, LONG);
typedef LONG (WINAPI *PFN_InterlockedCompareExchange)(LONG volatile*, LONG, LONG);

static LONG WINAPI TestExceptionFilter(EXCEPTION_POINTERS* info) {
    (void)info;
    return EXCEPTION_EXECUTE_HANDLER;
}

int main(void) {
    /* 1. Direct + dynamic SetHandleCount (stdcall 1 arg) */
    HMODULE hK32 = GetModuleHandleA("kernel32.dll");
    if (!hK32) {
        printf("FAIL_NO_K32\n");
        ExitProcess(1);
    }

    UINT hc_direct = SetHandleCount(64);
    PFN_SetHandleCount pSetHandleCount = (PFN_SetHandleCount)GetProcAddress(hK32, "SetHandleCount");
    if (!pSetHandleCount || hc_direct != 64 || pSetHandleCount(128) != 128) {
        printf("FAIL_SET_HANDLE_COUNT\n");
        ExitProcess(2);
    }

    /* 2. Version checks (XP = 5.1.2600) */
    DWORD ver = GetVersion();
    if ((ver & 0xFFU) != 5U || ((ver >> 8) & 0xFFU) != 1U || ((ver >> 16) & 0xFFFFU) != 2600U) {
        printf("FAIL_GET_VERSION 0x%08lX\n", (unsigned long)ver);
        ExitProcess(3);
    }

    OSVERSIONINFOA ova;
    ZeroMemory(&ova, sizeof(ova));
    ova.dwOSVersionInfoSize = sizeof(ova);
    if (!GetVersionExA(&ova) || ova.dwMajorVersion != 5 || ova.dwMinorVersion != 1 ||
        ova.dwBuildNumber != 2600 || ova.dwPlatformId != VER_PLATFORM_WIN32_NT) {
        printf("FAIL_GET_VERSION_EX_A\n");
        ExitProcess(4);
    }

    OSVERSIONINFOW ovw;
    ZeroMemory(&ovw, sizeof(ovw));
    ovw.dwOSVersionInfoSize = sizeof(ovw);
    if (!GetVersionExW(&ovw) || ovw.dwMajorVersion != 5 || ovw.dwMinorVersion != 1 ||
        ovw.dwBuildNumber != 2600 || ovw.dwPlatformId != VER_PLATFORM_WIN32_NT) {
        printf("FAIL_GET_VERSION_EX_W\n");
        ExitProcess(5);
    }

    /* 3. Environment strings */
    LPCH env1 = GetEnvironmentStrings();
    PFN_GetEnvironmentStringsA pGetEnvA = (PFN_GetEnvironmentStringsA)GetProcAddress(hK32, "GetEnvironmentStringsA");
    if (!env1 || !pGetEnvA) {
        printf("FAIL_ENV_PTR\n");
        ExitProcess(6);
    }
    LPCH env2 = pGetEnvA();
    if (!env2) {
        printf("FAIL_ENV_A_PTR\n");
        ExitProcess(7);
    }
    if (!FreeEnvironmentStringsA(env1) || !FreeEnvironmentStringsA(env2)) {
        printf("FAIL_FREE_ENV\n");
        ExitProcess(8);
    }

    /* 4. Code page / CPInfo / StringType / LCMapString */
    if (GetACP() != 932 || GetOEMCP() != 932) {
        printf("FAIL_CP\n");
        ExitProcess(9);
    }
    CPINFO cpinfo;
    ZeroMemory(&cpinfo, sizeof(cpinfo));
    if (!GetCPInfo(932, &cpinfo) || cpinfo.MaxCharSize != 2 || cpinfo.DefaultChar[0] != '?' ||
        cpinfo.LeadByte[0] != 0x81 || cpinfo.LeadByte[1] != 0x9F ||
        cpinfo.LeadByte[2] != 0xE0 || cpinfo.LeadByte[3] != 0xFC) {
        printf("FAIL_CPINFO\n");
        ExitProcess(10);
    }

    WORD ctA[6] = {0};
    if (!GetStringTypeA(0x0411, CT_CTYPE1, "Ab9 !", 5, ctA) ||
        !(ctA[0] & C1_UPPER) || !(ctA[1] & C1_LOWER) || !(ctA[2] & C1_DIGIT) || !(ctA[3] & C1_SPACE) || !(ctA[4] & C1_PUNCT)) {
        printf("FAIL_STRTYPE_A\n");
        ExitProcess(11);
    }

    WORD ctExA[4] = {0};
    if (!GetStringTypeExA(0x0411, CT_CTYPE1, "Z0", -1, ctExA) ||
        !(ctExA[0] & C1_UPPER) || !(ctExA[1] & C1_DIGIT)) {
        printf("FAIL_STRTYPE_EX_A\n");
        ExitProcess(12);
    }

    WORD ctW[4] = {0};
    if (!GetStringTypeW(CT_CTYPE1, L"aB3", 3, ctW) ||
        !(ctW[0] & C1_LOWER) || !(ctW[1] & C1_UPPER) || !(ctW[2] & C1_DIGIT)) {
        printf("FAIL_STRTYPE_W\n");
        ExitProcess(13);
    }

    char mappedA[16] = {0};
    if (LCMapStringA(0x0411, LCMAP_UPPERCASE, "th07", 4, mappedA, sizeof(mappedA)) != 4 ||
        memcmp(mappedA, "TH07", 4) != 0) {
        printf("FAIL_LCMAP_A\n");
        ExitProcess(14);
    }
    WCHAR mappedW[16] = {0};
    if (LCMapStringW(0x0411, LCMAP_LOWERCASE, L"PCB", 3, mappedW, 16) != 3 ||
        mappedW[0] != L'p' || mappedW[1] != L'c' || mappedW[2] != L'b') {
        printf("FAIL_LCMAP_W\n");
        ExitProcess(15);
    }

    /* 5. StartupInfo / CommandLine / Heap / Exceptions / Debugger / CPU */
    STARTUPINFOA sia;
    FillMemory(&sia, sizeof(sia), 0xCC);
    GetStartupInfoA(&sia);
    if (sia.cb != sizeof(STARTUPINFOA) || sia.dwFlags != 0) {
        printf("FAIL_STARTUP_A\n");
        ExitProcess(16);
    }
    STARTUPINFOW siw;
    FillMemory(&siw, sizeof(siw), 0xCC);
    GetStartupInfoW(&siw);
    if (siw.cb != sizeof(STARTUPINFOW) || siw.dwFlags != 0) {
        printf("FAIL_STARTUP_W\n");
        ExitProcess(17);
    }
    if (!GetCommandLineA() || !GetCommandLineW()) {
        printf("FAIL_CMDLINE\n");
        ExitProcess(18);
    }

    HANDLE heap = GetProcessHeap();
    void* blk = HeapAlloc(heap, HEAP_ZERO_MEMORY, 128);
    if (!blk || HeapSize(heap, 0, blk) < 128 || !HeapValidate(heap, 0, blk)) {
        printf("FAIL_HEAP\n");
        ExitProcess(19);
    }
    HeapFree(heap, 0, blk);

    LPTOP_LEVEL_EXCEPTION_FILTER prev = SetUnhandledExceptionFilter(TestExceptionFilter);
    if (SetUnhandledExceptionFilter(prev) != TestExceptionFilter) {
        printf("FAIL_EX_FILTER\n");
        ExitProcess(20);
    }
    if (IsDebuggerPresent() != FALSE || !IsProcessorFeaturePresent(PF_XMMI64_INSTRUCTIONS_AVAILABLE)) {
        printf("FAIL_DBG_CPU\n");
        ExitProcess(21);
    }

    /* 6. Interlocked APIs via GetProcAddress (ensures HLE stdcall stack balance) */
    PFN_InterlockedIncDec pInc = (PFN_InterlockedIncDec)GetProcAddress(hK32, "InterlockedIncrement");
    PFN_InterlockedIncDec pDec = (PFN_InterlockedIncDec)GetProcAddress(hK32, "InterlockedDecrement");
    PFN_InterlockedExchange pExch = (PFN_InterlockedExchange)GetProcAddress(hK32, "InterlockedExchange");
    PFN_InterlockedCompareExchange pCmpExch = (PFN_InterlockedCompareExchange)GetProcAddress(hK32, "InterlockedCompareExchange");
    volatile LONG atom = 10;
    if (!pInc || !pDec || !pExch || !pCmpExch ||
        pInc(&atom) != 11 || atom != 11 ||
        pDec(&atom) != 10 || atom != 10 ||
        pExch(&atom, 42) != 10 || atom != 42 ||
        pCmpExch(&atom, 99, 42) != 42 || atom != 99 ||
        pCmpExch(&atom, 77, 12) != 99 || atom != 99) {
        printf("FAIL_INTERLOCKED\n");
        ExitProcess(22);
    }

    /* 7. FLS */
    DWORD fls = FlsAlloc(NULL);
    if (fls == FLS_OUT_OF_INDEXES || !FlsSetValue(fls, (PVOID)(uintptr_t)0x12345678U) ||
        (uintptr_t)FlsGetValue(fls) != 0x12345678U || !FlsFree(fls)) {
        printf("FAIL_FLS\n");
        ExitProcess(23);
    }

    /* 8. TimeZone + GetFileType */
    TIME_ZONE_INFORMATION tzi;
    ZeroMemory(&tzi, sizeof(tzi));
    GetTimeZoneInformation(&tzi);
    if (tzi.Bias != -540) {
        printf("FAIL_TZ %ld\n", (long)tzi.Bias);
        ExitProcess(24);
    }

    if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_CHAR) {
        printf("FAIL_FILETYPE_STDOUT\n");
        ExitProcess(25);
    }
    HANDLE hFile = CreateFileA("crt_test.tmp", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE || GetFileType(hFile) != FILE_TYPE_DISK) {
        printf("FAIL_FILETYPE_DISK\n");
        ExitProcess(26);
    }
    CloseHandle(hFile);

    printf("CRT_INIT_OK hc=%u ver=0x%08lX\n", hc_direct, (unsigned long)ver);
    fflush(stdout);
    ExitProcess(0);
    return 0;
}
