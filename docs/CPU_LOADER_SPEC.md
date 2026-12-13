# CPU コア・PE32/PE32+ ローダー・メモリ・ABI 仕様書 (`docs/CPU_LOADER_SPEC.md`)

本ドキュメントは、AetherWin の基盤層（Unicorn Engine ラッパー、仮想メモリ、PE ローダー、IAT トランポリン、呼び出し規約、コールバック再入）の厳密な仕様を定義する。ここでの1バイトのズレが実行時クラッシュに直結するため、すべての定数と手順を厳守すること。

## 1. Unicorn Engine 初期化とモード切替

PE ヘッダの `OptionalHeader.Magic` によりアーキテクチャを自動判定し、Unicorn インスタンスを生成する。

| PE 種別 | Magic 値 | Unicorn Arch / Mode | ポインタ幅 | 汎用レジスタ |
| :--- | :--- | :--- | :--- | :--- |
| **PE32 (32bit Win32)** | `0x010B` | `UC_ARCH_X86`, `UC_MODE_32` | 4 バイト | `EAX, EBX, ECX, EDX, ESI, EDI, EBP, ESP, EIP` |
| **PE32+ (64bit Win64)** | `0x020B` | `UC_ARCH_X86`, `UC_MODE_64` | 8 バイト | `RAX..R15, RIP, XMM0..XMM15` |

### 必須初期化チェック
- `uc_open` 失敗時はエラーコード（`uc_strerror(err)`）をログ出力して安全に中止する。
- 未マップ領域へのアクセス（`UC_HOOK_MEM_READ_UNMAPPED`, `UC_HOOK_MEM_WRITE_UNMAPPED`, `UC_HOOK_MEM_FETCH_UNMAPPED`）および不正命令（`UC_HOOK_INSN_INVALID`）を必ずフック登録し、発生アドレス・アクセスサイズ・直前 `EIP/RIP`・直近 16 件の HLE API ログをダンプして停止する。

## 2. ゲスト仮想メモリマップ & アロケータ (`memory_manager.hpp`)

**絶対ルール**: Unicorn の `uc_mem_map(uc, addr, size, perms)` は `addr` と `size` が両方 `0x1000`（4096 バイト）の倍数でないと `UC_ERR_ARG` を返す。`MemoryManager` はすべてのマップ要求を `AlignDown(addr, 0x1000)` / `AlignUp(size, 0x1000)` で正規化し、既存のマップ範囲と重複しないよう区間管理（`std::map<uint64_t, MemRegion>`）を行うこと。

| 領域 | 32bit 固定アドレス帯 | 64bit 固定アドレス帯 | 初期サイズ / 権限 |
| :--- | :--- | :--- | :--- |
| **イメージ配置** | `ImageBase`（通常 `0x00400000`） | `ImageBase`（通常 `0x140000000`） | `SizeOfImage` 4KB 切り上げ（`UC_PROT_ALL`） |
| **メインスタック** | `0x00100000` – `0x002FFFFF` | `0x00000000_00800000` – `0x00BFFFFF` | 32bit: 2MB / 64bit: 4MB（`RW`） |
| **動的ヒープ / VirtualAlloc** | `0x10000000` – `0x6FFFFFFF` | `0x00000002_00000000` – `0x0000000F_FFFFFFFF` | 要求時に 4KB 単位で動的マップ（`RW` / `RWX`） |
| **TEB / PEB / GDT** | `0x7EFD0000` – `0x7EFFFFFF` | `0x00007FF0_00000000` – `0x00007FF0_0002FFFF` | 192KB（`RW`） |
| **COM vtable & オブジェクト** | `0x7E000000` – `0x7EFFFFFF` | `0x00007FF1_00000000` – `0x00007FF1_00FFFFFF` | 16MB（`RW`） |
| **HLE トランポリン領域** | `0x7F000000` – `0x7F0FFFFF` | `0x00007FFF_00000000` – `0x00007FFF_000FFFFF` | 1MB（`RX`） |
| **戻りセンチネル領域** | `0x7FF00000`（4KB） | `0x00007FFF_FFF00000`（4KB） | 4KB（`RX`、`HLT` 配置） |

### スタック初期値（重要）
- 32bit: `ESP = 0x002FF000`、`[ESP] = RETURN_SENTINEL_32`（エントリーポイントが `RET` したときに安全終了できるようにする）。
- 64bit: `RSP = 0x00BFF000 - 0x28`（16 バイトアラインメント + シャドウスペース 32 バイト + 戻りアドレス 8 バイト = `[RSP] = RETURN_SENTINEL_64`）。

## 3. PE32 / PE32+ ローダー仕様 (`pe_loader.hpp`)

1. **ヘッダ検証**:
   - DOS ヘッダ `e_magic == 0x5A4D` (`"MZ"`)、`e_lfanew` から NT ヘッダ署名 `0x00004550` (`"PE\0\0"`) を検証。
   - `FileHeader.Machine`: `0x014C` (x86) または `0x8664` (x86_64)。
   - `OptionalHeader.Magic`: `0x010B` (PE32) または `0x020B` (PE32+)。DataDirectory 開始オフセットは PE32 と PE32+ で異なるため（PE32 は OptionalHeader + 96、PE32+ は + 112）、必ず構造体を分けてパースすること。
2. **セクション展開**:
   - `SizeOfHeaders` 分を `ImageBase` へコピー。
   - 各 `IMAGE_SECTION_HEADER` について `SizeOfRawData` 分を `ImageBase + VirtualAddress` へ書き込み、`VirtualSize > SizeOfRawData` の残余領域はゼロ埋め（`.bss` 対応）。
3. **ベースリロケーション (`.reloc`, DataDirectory[5])**:
   - 希望 `ImageBase` が既に使用中で別ベースへロードした場合のみ適用。
   - `IMAGE_REL_BASED_HIGHLOW` (3): 32bit 加算、`IMAGE_REL_BASED_DIR64` (10): 64bit 加算、`IMAGE_REL_BASED_ABSOLUTE` (0): スキップ。
4. **インポート解決 (IAT, DataDirectory[1])**:
   - 各 `IMAGE_IMPORT_DESCRIPTOR` の DLL 名を小文字正規化（例: `KERNEL32.dll` → `kernel32.dll`）。
   - `OriginalFirstThunk`（0 の場合は `FirstThunk`）を走査し、最上位ビット（32bit: `0x80000000`, 64bit: `1ULL << 63`）で序数インポートか名前インポートかを判定。
   - HLE ディスパッチャから一意のスタブアドレス `stub_addr = STUB_BASE + id * 8` を発行し、`FirstThunk`（IAT）の該当エントリへ書き込む。
5. **エクスポート / 遅延ロード**:
   - `GetProcAddress` 用に動的発行スタブも同一トランポリン領域から払い出す。

## 4. TEB / PEB とセグメントレジスタ最小構築

CRT（MSVC / MinGW 静的リンク含む）は起動直後に `FS:[0]`（32bit）または `GS:[0x30]` / `GS:[0x60]`（64bit）へアクセスする。未設定だと起動10命令目で必ず落ちるため、ロード時に以下を必ず初期化する。

- **32bit (`FS` セグメント)**:
  - `TEB_ADDR = 0x7EFDD000`, `PEB_ADDR = 0x7EFDE000`。
  - `[TEB + 0x00] = 0xFFFFFFFF`（SEH チェーン終端）、`[TEB + 0x04] = StackBase`、`[TEB + 0x08] = StackLimit`、`[TEB + 0x18] = TEB_ADDR`（Self ポインタ）、`[TEB + 0x20] = PID (1000)`、`[TEB + 0x24] = TID (1001)`、`[TEB + 0x30] = PEB_ADDR`。
  - GDT を `0x7EFD0000` に配置し、`UC_X86_REG_GDTR` と `UC_X86_REG_FS` セレクタ（ベース = `TEB_ADDR`, リミット = `0xFFFF`）を設定する。
- **64bit (`GS` セグメント)**:
  - `TEB_ADDR = 0x00007FF0_00000000`, `PEB_ADDR = 0x00007FF0_00010000`。
  - `[TEB + 0x08] = StackBase`, `[TEB + 0x10] = StackLimit`, `[TEB + 0x30] = TEB_ADDR`, `[TEB + 0x60] = PEB_ADDR`。
  - `UC_X86_REG_GS_BASE` に `TEB_ADDR` を直接書き込む（64bit では MSR/Base 書き込みのみで完了する）。

## 5. HLE トランポリン & 呼び出し規約ディスパッチャ (`dispatcher.hpp`)

### 確実で高速なトラップ方式（重要）
- トランポリン領域（`STUB_BASE` ～ `STUB_BASE + 1MB`）の各 8 バイトスロットの先頭に `0x90`（`NOP`）を埋め、**トランポリン範囲のみを対象とした `UC_HOOK_CODE`** を1つだけ登録する（全命令フックは絶対禁止：極端に遅くなるため）。
- フック発火時：
  1. `stub_id = (address - STUB_BASE) / 8` から登録済み HLE ハンドラを引く。
  2. 戻りアドレスを読み出す（32bit: `[ESP]`、64bit: `[RSP]`）。
  3. HLE ハンドラを実行する。
  4. ハンドラが返した戻り値（`uint64_t`）を `EAX`（32bit）または `RAX`（64bit）へ設定する（浮動小数点戻り値がある場合は `XMM0` / `ST0`）。
  5. **スタック調整とリターン**:
     - **32bit `stdcall`**: `ESP += 4 + arg_count * 4`、`EIP = return_addr`。
     - **32bit `cdecl`**: `ESP += 4`、`EIP = return_addr`。
     - **32bit `thiscall`**: `this = ECX`、スタック引数は `stdcall` と同じく `ESP += 4 + stack_arg_count * 4`、`EIP = return_addr`。
     - **64bit Win64**: `RSP += 8`、`RIP = return_addr`（シャドウスペースは呼び出し側が管理するためポップしない）。
  6. `EIP/RIP` を書き換えたことで Unicorn は即座に呼び出し元へ戻る（`NOP` を実行した後に新しい `EIP/RIP` へ遷移しないよう、必要なら `uc_emu_stop` → 外側ディスパッチループで再スタートする設計にすると、すべての Unicorn バージョンで 100% 確実に動作し、再入コールバックとも整合する）。

### 推奨実行ループ（再入安全なトランポリン制御）
Unicorn の `UC_HOOK_CODE` 内で `EIP/RIP` を書き換える挙動はバージョンや基本ブロック結合によって微妙な差が出ることがある。**最も安全で失敗しない方式**は以下の通り：

1. トランポリンフックが発火したら、`pending_stub_id = stub_id` を記録し、`uc_emu_stop(uc)` を呼んで一度抜ける。
2. 外側の `Emulator::RunLoop()` が `pending_stub_id` を処理（HLE ハンドラ実行・戻り値セット・`ESP/RSP` と `EIP/RIP` 更新）してから、`uc_emu_start(uc, next_ip, ...)` を再開する。
3. この方式なら **HLE ハンドラ内部からゲスト関数（`WndProc` や `EnumDevices` コールバック等）をネスト実行（`CallGuestFunction`）しても Unicorn の内部状態が絶対に壊れない**。

### ゲストコールバック呼び出し規約 (`CallGuestFunction`)
`DispatchMessage` からゲストの `WndProc(hwnd, msg, wparam, lparam)` を呼ぶ場合：
1. 現在の全レジスタ（`EAX..EIP` または `RAX..RIP`）を退避。
2. 引数をスタック（32bit: 右から左へプッシュ、`stdcall`）またはレジスタ（64bit: `RCX, RDX, R8, R9` + シャドウスペース 32B）に積む。
3. 戻り先アドレスとして `RETURN_SENTINEL` をプッシュ。
4. `uc_emu_start(uc, callback_addr, RETURN_SENTINEL, 0, 0)` を（同じ外側 HLE ディスパッチループ経由で）実行し、`EIP/RIP == RETURN_SENTINEL` に到達したら戻り値（`EAX/RAX`）を取得。
5. 退避したレジスタを復元して元の HLE ハンドラへ返す。
