# AetherWin

[![Build iOS Unsigned IPA](https://github.com/s86419549-ui/AetherWin/actions/workflows/build-ios.yml/badge.svg)](https://github.com/s86419549-ui/AetherWin/actions/workflows/build-ios.yml)
[![Release iOS IPA](https://github.com/s86419549-ui/AetherWin/actions/workflows/release-ios.yml/badge.svg)](https://github.com/s86419549-ui/AetherWin/actions/workflows/release-ios.yml)
![Platform](https://img.shields.io/badge/Platform-iOS%2017.0%2B%20ARM64-blue)
![Core](https://img.shields.io/badge/Core-C%2B%2B20%20%7C%20Unicorn%20v2%20%7C%20Metal-informational)

**AetherWin** は、非脱獄・JIT 有効化済みの iOS デバイス上で **Windows 実行ファイル（PE32 32bit / PE32+ 64bit `.exe`）を OS ブートなしで直接高速実行する** ユーザー空間エミュレータです。

> **開発・検証状況**: コアエンジン（M1〜M3 + 32bit `/MT` MSVC CRT 初期化 + FPU/SSE 制御ワード初期化 + D3D8 デバイス/3D・`TEXTURE0` 行列・ダーティ管理バックバッファ・ビュー空間フォグ・サーフェス転送・TSS パイプライン + D3D9/`d3dx9_*.dll` 全17関数・純 C++20 画像デコーダ [PNG/BMP/JPEG/TGA]・`th12.exe` 不足 41 IAT 完全対応 + 1フレーム完全詳細ダンプ `[D3D][DUMP]`・`[D3D][STUB]` 可視化 + Metal 3重バッファリング/動的リングバンプアロケータ/連続描画バッチング + `uc_mem_map_ptr` 直接ホストメモリ参照/free-list ヒープ・COM スロット再利用/D3D・DirectSound8 RAII 解放/ゼロアロケーション HLE ディスパッチ + `[PERF]` 経時監視プロファイラ [`activeTex`/`metalBufs`/`audioBufs`/`jitUsedMB`/`jitFlushes`/`rssMB`] + DirectSound8 `IDirectSoundNotify`/協調スレッド/ロックフリー位置取得・Float32 ソフトクリップ・`[AUDIO][STATS]` + 入力ニュートラル/状態変化トレース + 構造化診断ログ）は Windows 11 ローカル環境において、MSVC でビルドした実 32bit/64bit `.exe` フィクスチャを用いた Headless 自動テスト（`ctest` **15/15 スイート**）にすべて合格しています。iOS アプリ層（M4）は iOS 26/27 TXM（Split-W^X 32MB プール＋StikDebug `universal.js` 連携）、`.txt` セッションログ自動書き出し・手動 1フレーム詳細ダンプ UI・アプリ内ログ共有 UI、および `touchesCancelled` / 非アクティブ時リセット対応の仮想パッドを備え、GitHub Actions（`macos-15` + XcodeGen + `xcodebuild`）により ARM64 未署名 `.ipa` を自動ビルド・リリースします。

---

## 主な特徴

- **PE32 (x86) / PE32+ (x86_64) 両対応**: PE ヘッダの `OptionalHeader.Magic` に応じて Unicorn Engine v2（`UC_MODE_32` / `UC_MODE_64`）を自動切り替えし、`.reloc` 再配置・IAT トランポリン解決・TEB/PEB 構築を実行。
- **iOS 26/27 TXM（Split-W^X）JIT コードキャッシュ対応**: `IOSJITAllocator` が StikDebug `universal.js` 互換プロトコル（`JIT26PrepareRegion` / `JIT26Detach`）で 32 MiB の RX 領域を確保し、`vm_remap` による RW ミラーを生成。Unicorn v2.1.1 側の外部コードキャッシュパッチ（`uc_ios_set_jit_pool` / `uc_tcg_splitwx_diff`）と `sys_dcache_flush` + `sys_icache_invalidate` により TXM 環境でも安全に JIT 実行。
- **直接 Win32 / Win64 HLE（High-Level Emulation）**: Windows OS イメージや仮想マシンを起動せず、`kernel32`（MSVC 6.0/7.x CRT 起動・システム情報/ロケール/例外 API 含む）・`user32`・`gdi32`（DIB・フォント/テキスト）・`winmm`（タイマー・ジョイスティック・MIDI スタブ）・`ole32`（`CoInitialize`/`CoUninitialize`/`CoCreateInstance`）・`ucrtbase`・`d3d9`・`d3d8`・`dsound`・`dinput8`・`xinput1_4` を C++20 で直接実装。起動ヘッダ `[BOOT]`・IAT 未実装一覧 `[LOADER]`・`[VFS][MISS]` / `[HLE][MISS]`・D3D8 1フレーム完全詳細ダンプ `[D3D][DUMP]`（自動 3D/20+ テクスチャトリガ＋手動トリガ）＆未実装 COM スタブ可視化 `[D3D][STUB]`・終了/クラッシュ時の全レジスタ＋スタック上位 16 ワード＋直近 64 件 HLE/COM 履歴ダンプに対応。
- **自動セッションログ & iOS ログ共有 UI**: 起動ごとに `Documents/Logs/<ExeName>_YYYYMMDD_HHMMSS.txt` と `latest.txt` へ同期フラッシュ書き出し（最新 20 件ローテーション）し、ネイティブ例外・シグナル（`SIGSEGV`/`SIGBUS`/`SIGABRT`/`SIGILL`）時のバックトレース記録にも対応。ライブラリ画面・ゲーム HUD から `LogViewerView` を開き、カテゴリ別フィルタ（ALL / WARN+ERR / VFS / D3D / AUDIO / INPUT）・手動「1フレーム詳細ダンプ」・全文コピー・`ShareLink` による `.txt` 共有が可能。
- **再入安全なトランポリン & コールバック制御**: ゲストの `WndProc` や `IDirectInput8::EnumDevices` コールバックを `uc_context_save` / `uc_context_restore` でレジスタ退避した上でネスト実行可能。
- **Shift-JIS（CP932）組み込み変換 & ケースインセンシティブ VFS**: プラットフォーム非依存の CP932 ↔ UTF-16/UTF-8 変換テーブル（`core/src/cp932_table.inl`）と大文字小文字を区別しない仮想ファイルシステムを内蔵し、日本語ファイル名やパス区切りを正確に解決。
- **iOS ゲームライブラリ管理 UI**: フォルダ／単体 `.exe` の分離インポート、バックグラウンドコピー＆進捗表示、`Documents/Games/`・`Documents/` 直下の自動スキャン、フォルダ内複数 `.exe` の起動選択＆メイン `.exe` 記憶に対応。
- **Metal 固定機能パイプライン・AVAudioEngine・GameController 統合**:
  - Direct3D 8/9 の FVF 頂点・テクスチャ形式変換を共通 `D3DDeviceState` で処理し、`MetalRenderBackend` へ転送。
  - DirectSound リングバッファ（ラップアラウンド `Lock`/`Unlock` 対応）をソフトウェアリサンプリングし、`AVAudioSourceNode` で再生。
  - `GCController`（`CoreHaptics` 振動対応）・`GCKeyboard`・`GCMouse`・3 モードのタッチ操作（STG 相対ドラッグ / 仮想ゲームパッド / 仮想トラックパッド）をゲーム別 JSON プロファイルで管理。

---

## 対応アーキテクチャ（PE32 / PE32+）

| 項目 | PE32 (32bit Win32) | PE32+ (64bit Win64) |
| :--- | :--- | :--- |
| **Magic / Machine** | `0x010B` / `0x014C` (x86) | `0x020B` / `0x8664` (x86_64) |
| **Unicorn モード** | `UC_ARCH_X86`, `UC_MODE_32` | `UC_ARCH_X86`, `UC_MODE_64` |
| **メインスタック** | `0x00100000` – `0x002FFFFF` (2MB) | `0x00800000` – `0x00BFFFFF` (4MB) |
| **TEB / PEB** | GDT + `FS` セレクタ (`0x7EFDD000`) | `UC_X86_REG_GS_BASE` (`0x00007FF0_00000000`) |
| **HLE トランポリン** | `0x7F000000` – `0x7F0FFFFF` (1MB) | `0x00007FFF_00000000` – `0x00007FFF_000FFFFF` (1MB) |
| **呼び出し規約** | `stdcall` / `cdecl` / `thiscall` | Win64 ABI (`RCX, RDX, R8, R9` + 32B shadow) |

※ Unicorn の `uc_mem_map` 要件に従い、すべてのメモリマップは `MemoryManager` により `0x1000`（4KB）境界へ自動アラインされます。

---

## アーキテクチャ構成表

依存方向は上位層 → 下位層への厳密な一方向とし、`core/` 内に `<windows.h>` / Objective-C / Metal / UIKit 依存を含めません。

| レイヤー | 実装言語 | 依存先 | 主な役割 |
| :--- | :--- | :--- | :--- |
| **iOS UI / App 層** | Swift (SwiftUI) | ObjC++ Bridge (`AetherWinBridge.h`) | ライブラリ管理、Metal 画面、コントローラ設定、`JITDetector` / StikDebug 連携、`SessionLogger` / `LogViewerView` |
| **iOS ネイティブバックエンド / JIT 層** | Objective-C++ / Metal | `core/include/aetherwin/backends.hpp` | `MetalRenderBackend`, `AVAudioBackend`, `CoreTextRasterizer`, `IOSInputBackend`, `IOSJITAllocator` (TXM Split-W^X) |
| **Win32/Win64 HLE 層** | C++20 | CPU / Memory / VFS / Backends | OS API・CRT・32/64bit COM vtable・GDI/D3D/DirectSound/入力 |
| **ローダー & 実行コア層** | C++20 | Unicorn Engine v2 | PE32/PE32+ ローダー、4KB 仮想メモリ、IAT フック＆診断、ABI ディスパッチ |
| **CPU エミュレーション層** | C (Unicorn v2.1.1 + Split-W^X パッチ) | なし | x86 / x86_64 命令デコードおよび JIT 実行（`uc_ios_set_jit_pool` 対応） |

---

## サブシステム対応表（Graphics / Audio / Input）

### Graphics（GDI / Direct3D 8 & 9 → Metal）
- **GDI DIB / 動的日本語テキスト描画**: `CreateDIBSection`（1/8/16/24/32bpp・トップダウン/ボトムアップ・`BI_BITFIELDS`・RAII 解放）/ `BitBlt` / `StretchDIBits` / `SetDIBitsToDevice` / `GetDIBits` / `SetDIBits`（マスク不一致時の画素変換対応）/ `FillRect`（システムカラーブラシ対応）/ `PatBlt` に加え、`CreateFontA/W` / `CreateFontIndirectA/W` / `TextOutA/W` / `ExtTextOutA/W` / `DrawTextA/W` / `GetGlyphOutlineA/W` / `GetTextExtentPoint32A/W` / `GetTextMetricsA/W` を `ITextRasterizer` 経由で実装。テキスト・塗りつぶし・`SetPixel` で実 Win32 GDI 準拠の alpha クリア（`0` 書き込み／部分カバレッジ減衰）を行い、`th07.exe` 等の `InvertAlpha`（`pixel ^= alpha_mask`）方式の縁取り付き文字描画に対応。`CreateCompatibleDC` / `SelectObject` / `DeleteObject` は既定ストックオブジェクトを保持。iOS 実機では `CoreTextRasterizer`（`HiraginoSans` / `HiraMinProN` + `CTFontCreateForString` 日本語フォールバック）、ヘッドレス環境では純 C++20 `SoftwareTextRasterizer` でゲストメモリ上の DIB へ直接ラスタライズ。
- **Direct3D 8 / 9 FFP**: `IDirect3D8` / `IDirect3DDevice8`（全 98 スロット stdcall 引数テーブル・`GetBackBuffer`/`CopyRects` によるバックバッファ＆テクスチャサーフェス転送・`GetSurfaceLevel` `LockRect`/`UnlockRect`・`UpdateTexture`・`CreateRenderTarget`・`ResourceManagerDiscardBytes`・`SetTextureStageState` 等）および `IDirect3D9` / `IDirect3DDevice9` の正確な COM vtable を `D3DDeviceState` へ接続。`D3DPT_TRIANGLELIST`/`TRIANGLESTRIP`/`TRIANGLEFAN` 展開、`D3DFVF_DIFFUSE` 未指定頂点の白 `(1,1,1,1)` デフォルト化、非 `TEX1` FVF 時の未バインド扱い、アルファ無し形式（`X8R8G8B8`/`R5G6B5`/`X1R5G5B5`/`X4R4G4B4`）の `A=255` 補完、`Clear`（矩形配列 `pRects`・ビューポートクリップ・Z 専用クリア）に対応。
  - 頂点シェーダ: `vs_2d_rhw`（仮想解像度から Metal NDC 変換、Y 反転）、`vs_3d_mvp`（Direct3D 行ベクトル×行優先 World/View/Projection 行列、`D3DTS_TEXTURE0` テクスチャ座標変換・`D3DTSS_TEXTURETRANSFORMFLAGS`、ビュー空間深度ベース頂点/テーブルフォグ）。
  - フラグメントシェーダ: `fs_textured` / `fs_untextured`（Stage 0 `COLOROP`/`ALPHAOP`/`TEXTUREFACTOR`/`D3DTA_DIFFUSE`、テーブル/頂点フォグ `LINEAR`/`EXP`/`EXP2`、`ALPHATESTENABLE` + `ALPHAFUNC` による `discard_fragment()` 対応）。
  - 永続的な内部カラーバックバッファ（`offscreen_backbuffer_tex_`、`MTLLoadActionLoad` + `MTLStoreActionStore`）により、`D3DCLEAR_TARGET` を呼ばないフレーム（`th07.exe` 等の静的 HUD ダーティ矩形更新）でも `Present` を跨いで前フレーム内容を保持し、`Present` 時にフルスクリーンクアッド 1 ドローで drawable へ表示。
  - バックバッファ転送のダーティ管理（`bb_dirty_`）により、`CopyRects` または `LockRect`/`UnlockRect` 更新フレームのみバックバッファクアッドを描画。
  - 深度・カリング・ブレンド・サンプラーステート: `MTLDepthStencilState`（`ZENABLE`/`ZWRITEENABLE`/`ZFUNC` + `Depth32Float`）、`D3DRS_CULLMODE`、`D3DRS_SRCBLEND`/`DESTBLEND`/`BLENDOP` 組み合わせの PSO キャッシュ、および `ADDRESSU`/`ADDRESSV`（`WRAP`/`MIRROR`/`CLAMP`）サンプラーキャッシュ。
  - テクスチャ形式: `A8R8G8B8`, `X8R8G8B8`, `A8B8G8R8`, `X8B8G8R8`, `A4R4G4B4`, `X4R4G4B4`, `A1R5G5B5`, `X1R5G5B5`, `R5G6B5`, `R8G8B8`, `A8`, `L8`, `A8L8` ↔ `RGBA8888`。

### Audio（DirectSound 8 → `AVAudioEngine`）
- `DirectSoundCreate8` / `DirectSoundCreate`（名前・序数 `Ordinal_11` / `Ordinal_1` 両対応）および `IDirectSoundNotify`（`SetNotificationPositions`）。
- `IDirectSoundBuffer::Lock` / `Unlock` のリングバッファラップアラウンド（2 ポインタ返却・`DSBLOCK_FROMWRITECURSOR`）とホスト側 `SharedPcmBuffer` 同期、協調型ゲストスレッド（`CreateThread` / `WaitForMultipleObjects` / `MsgWaitForMultipleObjects` / `timeSetEvent`）による BGM ストリーミング更新に対応。
- 8bit/16bit・モノラル/ステレオ・任意周波数をハードウェア実出力サンプルレート（44.1kHz / 48kHz 等）へ線形補間リサンプリングし、`SetVolume` ミリベル・`SetPan` パンニング・2.5ms デクリックフェード・Float32 ヘッドルーム＋`tanh` ソフトクリッピングで合成。
- iOS 実機では `AVAudioEngine` + `AVAudioSourceNode`（8ms 希望 I/O バッファ・ゼロアロケーションプル・中断復帰対応）でリアルタイム再生し、`[AUDIO][STATS]` 診断統計を出力。

### Input（4 系統 API → iOS 入力デバイス）

| Windows HLE API | iOS ネイティブ入力ソース | 備考 |
| :--- | :--- | :--- |
| **`dinput8.dll`** (`DirectInput8Create`, `EnumDevices`, `GetDeviceState`) | `GCKeyboard`, `GCMouse`, `GCController`, 仮想入力 | キーボード 256B (`DIK_*`)・`DIMOUSESTATE`・`DIJOYSTATE` 対応 |
| **`xinput1_4.dll`** (`XInputGetState`, `XInputSetState`, 序数インポート) | `GCController` (`extendedGamepad`) + `CoreHaptics` | `XInputSetState` を `CHHapticEngine` 振動へリアルタイム転送 |
| **`winmm.dll`** (`joyGetNumDevs`, `joyGetDevCapsA/W`, `joyGetPosEx`) | `GCController` / 仮想ゲームパッド | レガシージョイスティック軸・POV・ボタン対応 |
| **`user32.dll`** (`GetAsyncKeyState`, `GetKeyState`, `WM_KEYDOWN` 等) | `IInputBackend` 統合状態 | DirectInput・仮想キーと同期 |

---

## iOS サイドロード & JIT 有効化手順

1. **未署名 IPA の取得**:
   - [GitHub Releases](https://github.com/s86419549-ui/AetherWin/releases) から `AetherWin-<version>-unsigned.ipa`（および検証用 `SHA256SUMS.txt`）をダウンロードします。
2. **サイドロード**:
   - AltStore / SideStore / Sideloadly 等を用いてご自身の Apple ID で署名し、iOS 17.0 以降のデバイスへインストールします。
3. **JIT 有効化（必須・iOS 26/27 TXM 対応）**:
   - AetherWin を起動し、画面上部バナーの **「StikDebug」** ボタンをタップして `StikDebug`（`script-name=universal.js`）で JIT をアタッチします。
   - AetherWin に戻る（または **「再確認」** をタップする）と `IOSJITAllocator` が 32 MiB の TXM Split-W^X プールを自動確保し、バナーが緑色の **`JIT Active (TXM 32MB 準備完了)`** に切り替わります。
4. **ゲームの追加と起動**:
   - 右上の「＋」から **「ゲームフォルダをインポート」** または **「単体 .exe をインポート」** を選ぶか、「ファイル」アプリで `このiPhone内/AetherWin/Games/` 配下にゲームフォルダを配置して一覧を更新します。

---

## ローカルビルド & 自動テスト手順（Windows 11）

Windows 11 環境では **Visual Studio MSVC (`cl.exe` x64 / x86) + CMake + Ninja** を使用してコアライブラリと実 `.exe` 自動テストを実行できます。

### 1. テストフィクスチャ（実 `.exe`）のビルド

```powershell
powershell -ExecutionPolicy Bypass -File tests\build_fixtures.ps1
```

これにより `tests\bin\` に以下が生成されます：
- `hello_cli_x86.exe` / `hello_cli_x64.exe`（M1: 整数・SSE2・CP932 ファイル I/O・`VirtualAlloc`/`HeapAlloc`・`ExitProcess(42)`）
- `gdi_window_x86.exe`（M2: `RegisterClassExA`・`CreateWindowExA`・`WM_CREATE` 再入・`CreateDIBSection` + `BitBlt`・入力反映）
- `mini_danmaku_d3d9_x86.exe`（M3: D3D9 スプライト描画・`AlphaBlend`/`Additive`・DirectSound 440Hz サイン波・DirectInput8 / XInput / `joyGetPosEx` / 振動）
- `msvc_crt_init_x86.exe`（`/MT` 32bit CRT 初期化：`SetHandleCount`, `GetVersionExA/W`, `GetEnvironmentStringsA`, `GetCPInfo`, `GetStringTypeA/ExA/W`, `LCMapStringA/W`, `Interlocked*`, `Fls*`, `GetTimeZoneInformation`, `GetFileType` 等）
- `d3d8_device_test_x86.exe`（`IDirect3DDevice8` スロット 6/7/8/9/10/27/40/41・`IDirect3DSurface8`・43 種の Win32/GDI/OLE/WinMM `stdcall` スタック整合検証）
- `diag_log_test_x86.exe`（`[BOOT]` / `[LOADER]` / `[VFS][MISS]` 重複集約 / `[HLE][MISS]` / `[D3D9]` / `[EXIT]` 16 ワードスタック・HLE 履歴ダンプ検証）
- `d3d8_render_test_x86.exe`（`CreateImageSurface` → `CopyRects` による BackBuffer/TextureSurface 転送、`TRIANGLESTRIP`/`TRIANGLEFAN` 展開、Diffuse なし FVF、Z クリア非破壊、`SetEnvironmentVariableA` 検証）
- `fpu_d3d8_fix_test_x86.exe`（x87 `FPCW`/`FPSW`/`FPTAG`・`MXCSR` 例外マスク初期化、`_controlfp`/`_control87`/`_fpreset`、512×256 `D3DFMT_A4R4G4B4` ピッチ＆ピクセル変換、`CopyRects`→`LockRect` 再ロック保持、`XYZRHW`・フォグ・`TEXTUREFACTOR`・`SetTextureStageState`、`RaiseException` スロットリング検証）
- `d3d8_3d_input_test_x86.exe`（D3D8 非 RHW 3D 描画・`SetTransform`・`SetViewport`・矩形指定 `Clear`・Z/カリング・フォグ・TSS・非 `TEX1` FVF 検証、および `dinput8`/`winmm`/`xinput`/`user32` 未接続＆ニュートラル軸値・`DIPROP_RANGE`・`[INPUT][TRACE]` 状態変化限定ログ検証）
- `d3d8_frame_dump_test_x86.exe`（D3D8 1フレーム完全詳細ダンプ `[D3D][DUMP]` の 3 トリガー `AUTO_FIRST_3D_XYZ` / `AUTO_ACTIVE_TEXTURES_GE_20` / `MANUAL`・`Clear`/`CopyRects`/`UpdateTexture`/`SetRenderTarget`/`SetViewport`/`SetTransform`/4種 Draw・先頭 4 頂点 `clip`/`ndc`・RenderState/TSS0・Metal 統計・`[D3D][STUB]` 重複抑止集約検証）
- `d3d8_tex_audio_test_x86.exe`（`D3DTS_TEXTURE0` UV 変換行列・`D3DTTFF_*`・`bb_dirty_` バックバッファ制御・`D3DFOG_LINEAR`、および DirectSound8 2分割ラップアラウンド `Lock`/`Unlock`・`IDirectSoundNotify`＋`CreateThread`（`count_hook`/`tb_flush` 非発生）＋`MsgWaitForMultipleObjects` ストリーミング・ステレオリンク型ピークリミッター・`SetVolume`/`SetPan`/`SetFrequency`・ソフトクリップ・`[AUDIO][STATS]` 検証）
- `perf_opt_test_x86.exe`（`RingBumpAllocator`・連続2D描画バッチング＆状態キャッシュキー・`MemoryManager::TranslateGuestPtr` 直接アクセス・125 フレーム実行での `[PERF]` 統計出力・ゼロアロケーション HLE 履歴ダンプ検証）
- `th12_perf_test_x86.exe`（`d3dx9_40.dll` 17関数・`user32.dll` 7関数・`kernel32.dll` 17関数の全 41 IAT 実装と `__stdcall` スタック整合、D3D9 `SetRenderTarget`/`GetRenderTarget` ピンポン・`StretchRect` マルチパス描画・`X8R8G8B8` 不透明アルファ・`EvictManagedResources`/`GetRasterStatus`、PNG/BMP デコード＆ColorKey 検証、free-list ヒープ結合・`FreeCom` 再利用、125 フレーム D3D9 テクスチャ/VB/DirectSound/Heap 生成・解放リーク検証＆拡張 `[PERF]` 出力）
- `persistent_bb_test_x86.exe`（フレーム 1 `Clear(TARGET|ZBUFFER)` で HUD＋プレイ領域描画 → フレーム 2 `Clear(ZBUFFER)` のみでプレイ領域＆ダーティ矩形更新時の永続バックバッファ HUD 保持検証）
- `gdi_text_test_x86.exe`（CP932 `"霊夢「まったく、春だっていうのに」"` の 24bpp トップダウン `TextOutA`＋初回 `SelectObject` 非 NULL 検証・32bpp ボトムアップ `OPAQUE` `DrawTextA`［`p[3]==0x00` alpha クリア］・16bpp `ExtTextOutA`・`1024×65 16bpp top-down` / `height=28` / NUL パディング `count=64` `TextOutA`・D3D8 `A4R4G4B4` 3回 `LockRect`/`UnlockRect` 再アップロード・東方 `InvertAlpha` パターン［`BITMAPV4HEADER A4R4G4B4`・`0xF000` 塗り・黒縁取り＋前景・`^= 0xF000`・D3D8 `512×64` 転送 RGBA 検証］・`GetDIBits` マスク変換・`FillRect(COLOR_WINDOW+1)`・`SetPixel` alpha クリア・`GetGlyphOutlineA`・`GetTextExtentPoint32A`・`GetTextMetricsA`・`GetDeviceCaps`・`comp=`/`masks=` & `[D3D][TEX] Upload` 診断ログ検証）

### 2. コア & テストランナーのビルド・実行

Visual Studio の `vcvarsall.bat x64` 環境で実行します（CMake 4.x で Unicorn 2.1.1 を構成するため `-DCMAKE_POLICY_VERSION_MINIMUM=3.5` が必要です）：

```cmd
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DAETHERWIN_BUILD_TESTS=ON
cmake --build build --target test_runner -j
build\tests\test_runner.exe --suite all
ctest --test-dir build --output-on-failure
```

---

## ディレクトリ構成

```text
AetherWin/
├── GEMINI.md                       # 自律実行ルール・設計制約
├── README.md                       # プロジェクト概要（本ファイル）
├── CHANGELOG.md                    # バージョン変更履歴
├── CMakeLists.txt                  # ルート CMake（Unicorn v2 + core + tests）
├── scripts/
│   └── patch_unicorn_ios_jit.py    # Unicorn v2.1.1 用 iOS TXM Split-W^X パッチ
├── docs/                           # 設計・HLE・描画/音声/入力・iOS・テスト・リリース仕様書
├── core/
│   ├── CMakeLists.txt
│   ├── include/aetherwin/          # プラットフォーム独立の C++20 ヘッダ
│   └── src/                        # CPU/メモリ/PE/VFS/CP932/Win32・DirectX HLE 実装
├── tests/
│   ├── CMakeLists.txt
│   ├── build_fixtures.ps1          # 32bit/64bit 実 .exe フィクスチャビルドスクリプト
│   ├── fixtures/                   # hello_cli.c, gdi_window.c, mini_danmaku_d3d9.c, msvc_crt_init.c, d3d8_device_test.c, diag_log_test.c, d3d8_render_test.c, fpu_d3d8_fix_test.c, d3d8_3d_input_test.c, d3d8_frame_dump_test.c, d3d8_tex_audio_test.c, perf_opt_test.c, th12_perf_test.c, persistent_bb_test.c, gdi_text_test.c
│   └── test_runner.cpp             # M1〜M3 + CRT 初期化 + D3D8 ABI/描画 + 診断ログ + 高速化/プロファイラ Headless 自動検証スイート
├── ios/
│   ├── project.yml                 # XcodeGen 定義（iOS 17.0+ ARM64）
│   └── AetherWinApp/               # SwiftUI Views, IOSJITAllocator/JITDetector, ObjC++ Bridge, Metal/AVAudio/Input
└── .github/
    └── workflows/
        ├── build-ios.yml           # PR / Push 時 iOS ARM64 未署名 IPA ビルド検証
        └── release-ios.yml         # SemVer タグ / 手動トリガ時 GitHub Release 自動公開
```

---

## 免責事項 / ライセンス

- 本ソフトウェアは、ユーザー自身が正当に所有・保有する Windows 実行ファイルおよびゲームデータのみを実行する目的で設計されています。著作権で保護されたソフトウェアやゲームデータの複製・配布は行いません。
- 実行対象ソフトウェアのライセンスおよび利用規約の遵守は、利用者自身の責任において行ってください。
- CPU エミュレーション基盤として [Unicorn Engine v2](https://github.com/unicorn-engine/unicorn)（GPLv2）を利用しています。
