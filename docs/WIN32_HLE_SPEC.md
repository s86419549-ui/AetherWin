# Win32 / Win64 HLE・VFS・COM ブリッジ仕様書 (`docs/WIN32_HLE_SPEC.md`)

本ドキュメントは、`kernel32` / `user32` / `winmm` / `gdi32` / `ucrtbase` の HLE 仕様、仮想ファイルシステム（CP932 対応）、HANDLE 管理、および COM vtable 構築仕様を定義する。

## 1. 統一 HANDLE 管理 (`handle_table.hpp`)

Win32 の `HANDLE` は 32bit/64bit ともに数値トークンとして扱う。予約済み擬似ハンドルと衝突しないよう、通常ハンドルは `0x00010000` 以降を払い出す。

| ハンドル種別 | 値 / 範囲 | 用途 |
| :--- | :--- | :--- |
| `INVALID_HANDLE_VALUE` | `0xFFFFFFFF` (32bit) / `0xFFFFFFFFFFFFFFFF` (64bit) | ファイルオープン失敗時の戻り値 |
| 標準入出力擬似ハンドル | `0xFFFFFFF6` (`STDIN`), `0xFFFFFFF5` (`STDOUT`), `0xFFFFFFF4` (`STDERR`) | `GetStdHandle` / `WriteFile` でコンソール出力へ流す |
| 通常ハンドル | `0x00010000` ～ | ファイル、ヒープ、ウィンドウ（`HWND`）、DC（`HDC`）、ビットマップ、ミューテックス、スレッド |

## 2. 仮想ファイルシステム & CP932 対応 (`vfs.hpp`)

東方原作をはじめとする日本の Windows アプリは、Shift-JIS（CP932）エンコードのファイルパス・バックスラッシュ区切り・大文字小文字混在パス（例: `.\th06.cfg`, `DATA\bgm.wav`）を前提とする。

- **マウント構造**:
  - 実行 `.exe` が存在するディレクトリを `C:\Game\`（カレントディレクトリ）としてマウントする。
  - 相対パスはカレントディレクトリ基準、`C:\...` 等の絶対パスは仮想ルート配下へマッピングし、サンドボックス外へのパストラバーサル（`..` の上限超過）を禁止する。
- **ケースインセンシティブ解決**:
  - iOS の APFS はケースセンシティブである。ファイルオープン時に完全一致しない場合、親ディレクトリを走査して大文字小文字無視で一致する実ファイル名を返すキャッシュ付きリゾルバを実装すること。
- **CP932（Shift-JIS）↔ UTF-8 / UTF-16LE 変換**:
  - `core/` はプラットフォーム独立のため、Windows API や iconv に依存しない **軽量な組み込み CP932 ↔ Unicode（UTF-16 / UTF-8）変換テーブル** を `core/src/cp932.cpp` に実装する。
  - `MultiByteToWideChar(CP_ACP=0 | CP_OEMCP=1 | 932 | CP_UTF8=65001)` と `WideCharToMultiByte` はこの変換器を使用する。

## 3. 32bit / 64bit COM ブリッジ (`com_bridge.hpp`)

Direct3D 8/9、DirectSound、DirectInput 8 はすべて COM インターフェース（オブジェクト先頭に vtable ポインタが置かれた構造）で呼び出される。

### ゲストメモリ上のレイアウト
- ゲスト側が受け取る `IDirect3D9*` などのオブジェクトポインタ `obj_addr` は `COM_REGION_BASE` 内に確保する：
  - `[obj_addr + 0]` = `vtable_addr`（32bit は 4 バイト、64bit は 8 バイト）
  - `[obj_addr + ptr_size]` = `native_object_id`（C++ 側の実オブジェクトを引く 64bit ID）
- `vtable_addr` にはメソッド数分の HLE トランポリンアドレスを並べる：
  - `[vtable_addr + index * ptr_size] = stub_addr(method_id)`
- COM メソッドの呼び出し規約は **32bit では `stdcall`（第1スタック引数 `[ESP+4]` が `this = obj_addr`）**、**64bit では Win64（`RCX` が `this = obj_addr`）** である（`thiscall` ではない点に注意！）。
- すべての COM オブジェクトは先頭 3 スロットに `0: QueryInterface`, `1: AddRef`, `2: Release` を必ず配置すること。

## 4. 必須 DLL・関数実装一覧

### 4.1 `kernel32.dll`

| カテゴリ | 必須関数 | 実装要件・注意点 |
| :--- | :--- | :--- |
| **メモリ** | `VirtualAlloc`, `VirtualFree`, `VirtualProtect`, `HeapCreate`, `HeapDestroy`, `HeapAlloc`, `HeapReAlloc`, `HeapFree`, `GetProcessHeap`, `GlobalAlloc`, `GlobalLock`, `GlobalUnlock`, `GlobalFree`, `LocalAlloc`, `LocalFree` | `HEAP_ZERO_MEMORY` (0x08) 指定時は必ずゼロ埋め。`VirtualAlloc` は常に 4KB 境界かつゼロ埋め |
| **ファイル I/O** | `CreateFileA/W`, `ReadFile`, `WriteFile`, `SetFilePointer`, `SetFilePointerEx`, `GetFileSize`, `GetFileSizeEx`, `GetFileAttributesA/W`, `GetFileType`, `FlushFileBuffers`, `DeleteFileA/W`, `CreateDirectoryA/W`, `FindFirstFileA/W`, `FindNextFileA/W`, `FindClose`, `CloseHandle`, `GetCurrentDirectoryA/W`, `SetCurrentDirectoryA/W` | `STDOUT`/`STDERR` への `WriteFile` は `Emulator::OnConsoleOutput` コールバックへ送る（M1 テストで検証） |
| **時間** | `GetTickCount`, `GetTickCount64`, `QueryPerformanceCounter`, `QueryPerformanceFrequency`, `Sleep`, `GetLocalTime`, `GetSystemTime`, `GetSystemTimeAsFileTime` | `QueryPerformanceFrequency` は固定 `10000000` (10MHz) を返し、単調増加クロック（`std::chrono::steady_clock`）から計算。Headless テスト時は決定論的な仮想クロック切替をサポート |
| **プロセス・DLL** | `GetModuleHandleA/W`, `GetModuleFileNameA/W`, `LoadLibraryA/W`, `FreeLibrary`, `GetProcAddress`, `ExitProcess`, `GetCurrentProcess`, `GetCurrentProcessId`, `GetCurrentThread`, `GetCurrentThreadId`, `GetCommandLineA/W`, `GetStartupInfoA/W`, `GetEnvironmentStringsW`, `FreeEnvironmentStringsW`, `GetStdHandle`, `GetVersion`, `GetVersionExA/W`, `GetLastError`, `SetLastError` | `ExitProcess(code)` は `exit_code` を記録して実行ループを正常終了させる。`GetProcAddress` は HLE 登録済み関数ならトランポリンアドレスを返す |
| **同期・TLS** | `InitializeCriticalSection`, `InitializeCriticalSectionAndSpinCount`, `EnterCriticalSection`, `LeaveCriticalSection`, `DeleteCriticalSection`, `TlsAlloc`, `TlsFree`, `TlsGetValue`, `TlsSetValue`, `CreateMutexA/W`, `CreateEventA/W`, `SetEvent`, `ResetEvent`, `WaitForSingleObject`, `CreateThread` | 単一スレッド動作時は CriticalSection をノーオペレーション成功とし、TLS はスロット配列（最低 64 スロット）で管理 |
| **文字コード** | `MultiByteToWideChar`, `WideCharToMultiByte`, `GetACP`, `GetCPInfo`, `LCMapStringA/W`, `GetStringTypeW`, `IsDBCSLeadByte` | `GetACP` は `932`（日本語 Shift-JIS）を返す |

### 4.2 `user32.dll` & `gdi32.dll`

| DLL | 必須関数 | 実装要件・注意点 |
| :--- | :--- | :--- |
| **`user32.dll`** | `RegisterClassA/W`, `RegisterClassExA/W`, `CreateWindowExA/W`, `ShowWindow`, `UpdateWindow`, `DestroyWindow`, `MoveWindow`, `SetWindowPos`, `GetClientRect`, `GetWindowRect`, `AdjustWindowRect`, `AdjustWindowRectEx`, `SetWindowTextA/W`, `GetWindowLongA/W`, `SetWindowLongA/W`, `SetWindowLongPtrA/W` | ウィンドウクラス登録時に `lpfnWndProc` を記録。`CreateWindowEx` 内で `WM_CREATE` を同期配送する |
| **`user32.dll` (Msg/Input)** | `PeekMessageA/W`, `GetMessageA/W`, `TranslateMessage`, `DispatchMessageA/W`, `DefWindowProcA/W`, `PostQuitMessage`, `PostMessageA/W`, `SendMessageA/W`, `GetAsyncKeyState`, `GetKeyState`, `GetKeyboardState`, `GetCursorPos`, `ScreenToClient`, `ClientToScreen`, `ShowCursor`, `GetSystemMetrics`, `MessageBoxA/W` | `DispatchMessage` は `CallGuestFunction` で登録済み `WndProc` を呼び出す。`PeekMessage` が空のときにフレームペーシングのフックポイントを提供する |
| **`gdi32.dll`** | `GetDC`, `ReleaseDC`, `BeginPaint`, `EndPaint`, `CreateCompatibleDC`, `DeleteDC`, `SelectObject`, `DeleteObject`, `CreateDIBSection`, `BitBlt`, `StretchDIBits`, `SetDIBitsToDevice`, `GetStockObject`, `CreateSolidBrush`, `FillRect` | `CreateDIBSection` はゲストヒープにピクセルバッファを確保して `ppvBits` に返す。`BitBlt` / `StretchDIBits` 呼び出し時に BGRA→RGBA 変換して `IRenderBackend::PresentFramebuffer` を呼ぶ |

### 4.3 `winmm.dll`

- **タイマー**: `timeGetTime`（ミリ秒単調増加）、`timeBeginPeriod` / `timeEndPeriod`（成功 `TIMERR_NOERROR = 0` を返す）。
- **レガシージョイスティック**: `joyGetNumDevs`（`1` 以上を返す）、`joyGetDevCapsA/W`、`joyGetPos`、`joyGetPosEx`（`IInputBackend` から接続中コントローラの状態を `JOYINFOEX` へ書き込む）。

### 4.4 `ucrtbase.dll` / `msvcrt.dll` / `api-ms-win-crt-*`

動的リンクされた C ランタイム（MinGW / MSVC ビルドのテスト `.exe` を含む）を動かすため、以下の代表関数を HLE 実装する（`api-ms-win-crt-*` はすべて `ucrtbase.dll` へエイリアス解決すること）：
- `malloc`, `calloc`, `realloc`, `free`, `memcpy`, `memmove`, `memset`, `memcmp`, `strlen`, `strcpy`, `strncpy`, `strcmp`, `strncmp`, `sprintf`, `snprintf`, `printf`, `puts`, `putchar`, `fprintf`, `fopen`, `fread`, `fwrite`, `fseek`, `ftell`, `fclose`, `fflush`, `__acrt_iob_func`, `__stdio_common_vfprintf`, `exit`, `_exit`, `atoi`, `strtol`, `sin`, `cos`, `sqrt`, `atan2`, `floor`, `ceil`, `rand`, `srand`。

## 5. 未実装 API のフォールバック規約

- 未実装の API が IAT に出現した場合でもロードは失敗させず、専用スタブを割り当てる。
- 実行時に呼ばれた場合は `[HLE][WARN] Unimplemented API: <dll>!<func> at IP=0x...` を1回出力（同一APIの大量スパムを抑止）し、戻り値 `0`（または `S_OK`）を返して処理を継続する。
