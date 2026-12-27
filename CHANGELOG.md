# Changelog

All notable changes to this project will be documented in this file.

## [v0.4.13] - 2026-12-27

### Fixed
- **東方妖々夢 (`th07.exe`) GDI テキスト不可視問題の根本修正（Win32 GDI alpha クリア / `InvertAlpha` セマンティクス準拠）**:
  - **根本原因**: `th07.exe` の `TextHelper` は `1024×65 16bpp top-down` の `BITMAPV4HEADER`（`BI_BITFIELDS`・アルファマスク付き `A4R4G4B4`）DIBSection を `0xF000`（alpha 全ビット 1）で事前塗りつぶし、`TextOutA` で黒縁取り＋前景色を描画した後に `InvertAlpha`（`pixel ^= alpha_mask`）を実行する。従来の `gdi32.cpp` は `BlendTextCoverage`・`FillRectOnMappedDib`・`RenderTextAtToDc`・`GdiFillRectOnBitmap`・`SetPixel` で alpha に `255` を書き込んでいたため、`InvertAlpha` 後に背景・文字の両方が `alpha=0` になり、D3D8 `ALPHATEST` で全画素が破棄されていた。
  - **修正内容 (`core/src/hle/gdi32.cpp`, `gdi32.hpp`, `user32.cpp`)**:
    - `BlendTextCoverage`: `cov == 0` は既存画素・alpha を不変で保持、`cov == 255` は alpha を `0` へクリア、部分カバレッジは RGB をブレンドしつつ alpha を `da * (255 - cov) / 255` で `0` 方向へ減衰させ、実 Win32 GDI 準拠（および `InvertAlpha` 後の滑らかなアンチエイリアス縁取り）を実現。
    - `FillRectOnMappedDib` のデフォルト `alpha` を `0` に変更し、`RenderTextAtToDc`（`ETO_OPAQUE` / `OPAQUE` 背景塗り）・`GdiFillRectOnBitmap`（`user32!FillRect` / `PatBlt` / `BitBlt` ROP 塗り）・`SetPixel` でも alpha を `0` にクリアするよう修正。
    - `ReadDibHeaderExtras` を 16bpp / 32bpp 両方の `BI_BITFIELDS` マスク読み取りへ拡張。
    - `GdiState` に 1×1 ストック既定ビットマップ（`fallback_pixels`）を追加し、`CreateCompatibleDC` / `GetDC` / `BeginPaint` で既定ストックハンドルを設定。`SelectObject` が初回から非 NULL `HGDIOBJ` を返すよう修正し、`DeleteObject` はストックオブジェクトを破棄せず `1` を返すよう修正。
    - `GetDIBits` および `BitBlt` の高速 `memcpy` 経路に `compression` および `r_mask`/`g_mask`/`b_mask`/`a_mask` 一致条件を追加し、マスク不一致時は `ReadDibPixelRgba` / `WriteDibPixelRgba` で画素変換するよう修正。
    - `user32!FillRect` で Win32 システムカラーブラシ（`1 <= hbr <= 31`、`COLOR_xxx + 1`）を適切な `COLORREF` へ解決するよう修正。
- **Linux GCC 13 / MinGW ビルド互換修正**:
  - `core/src/memory_manager.cpp` の `std::min<uint64_t>` 型明示、`tests/test_runner.cpp` の `#include <cstring>` 追加、`tests/fixtures/fpu_d3d8_fix_test.c` の GCC インラインアセンブリ対応。

### Added
- **低ノイズ診断ログ**:
  - `gdi32.cpp`: 初回 `[GDI][TEXT]` ログおよび初回非空白 `[GDI][TEXT]` `#1` ログへ `comp=<compression> masks=0xR/0xG/0xB/0xA` を追加。
  - `d3d8.cpp`: `A4R4G4B4` (`fmt=26`) かつ `width >= 256` のテクスチャアップロード（`unlock_rect_count <= 5`）時に `[D3D][TEX] Upload id=... WxH fmt=26 nonZeroAlphaPx=... (unlock#...)` を出力。
- **回帰防止テスト拡張 (`tests/fixtures/gdi_text_test.c`, `tests/test_runner.cpp`)**:
  - Test 1 で初回 `SelectObject` の非 NULL 戻り値を検証。
  - Test 2 の期待値を実 Win32 準拠の `p[3] == 0x00`（GDI alpha クリア）へ更新。
  - Test 8 を追加し、東方 `InvertAlpha` パターン（`1024×65 16bpp top-down BITMAPV4HEADER A4R4G4B4`・`0xF000` 塗り・黒縁取り 4 回＋前景 1 回・`^= 0xF000`・D3D8 `512×64` `A4R4G4B4` 転送後の RGBA キャッシュで黒縁取り `3338px` / 前景 `2282px` / 余白 alpha 異常 `0px`）、`GetDIBits` `A4R4G4B4 -> X1R5G5B5` マスク変換（`0x0F00 -> 0x7C00`）、`FillRect(COLOR_WINDOW + 1)`、`SetPixel` の alpha クリア、および `[GDI][TEXT]` `comp=`/`masks=`・`[D3D][TEX] Upload` 診断ログを検証（Linux GCC 13 + MinGW-w64 `ctest` **15/15 PASS**）。

## [v0.4.12] - 2026-12-22

### Fixed
- **東方妖々夢 (`th07.exe`) CoreText 描画時の会話セリフ空欄問題の根本修正（RGBA 描画・明示的白 `CGColor`・実コンテキスト bounds 計測）**:
  - **根本原因**:
    1. `CoreTextRasterizer.mm` が `NSAttributedString` に `kCTForegroundColorFromContextAttributeName: @YES` のみを指定し、`DeviceGray`（`kCGImageAlphaNone`）の `CGBitmapContext` へ `CGContextSetTextMatrix` 未設定のまま描画していたため、iOS CoreText の日本語フォントカスケード時に前景色が黒 `(0, 0, 0, 1)` になり、ゼロ初期化バッファ上が全ゼロ（空白）になっていた。
    2. `CTLineGetImageBounds(line, nullptr)` に `NULL` コンテキストを渡していたため、CoreText が `CGRectNull` を返し単一グリフが空白扱いになる可能性があった。
  - **修正内容**:
    - `CoreTextRasterizer.mm` を純 CoreFoundation（`CFStringCreateWithCharacters` + `CFAttributedStringCreate`）へ刷新し、`kCTFontAttributeName` と明示的な不透明白 `kCTForegroundColorAttributeName`（`CGColorCreate`）を設定。
    - `RasterizeText` / `RasterizeGlyph` の両方を `DeviceRGB` + `kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big`（32bpp RGBA）コンテキストで描画し、`CTLineGetImageBounds` には実 1×1 スクラッチコンテキストを渡すよう修正。`CGContextSetTextMatrix(Identity)`・`kCGTextFill`・`CGContextSetRGBFillColor(1,1,1,1)` を明示し、`max(A, R, G, B)` をカバレッジとして抽出。
- **Shift-JIS（CP932）・GDI/USER32・診断ログの堅牢化**:
  - `cp932.cpp`: 未定義の有効 DBCS 2バイトペア遭遇時に後続バイトを巻き込まないよう 2バイトとも消費して `U+FFFD` を返すよう修正。
  - `gdi32.cpp` / `user32.cpp`: `ReadGuestText` / `DrawText` / `TabbedTextOut` で `count > strlen` 時の埋め込み NUL 終端以降を切り詰め。`ReadDibHeaderExtras` の `BI_BITFIELDS` マスク読み取りを `V4`/`V5` ヘッダでも常に `pbmi + 40` に修正。
  - 未実装だった GDI/USER32 補助 API（`GetDeviceCaps`, `GetTextFaceA/W`, `GetCharWidth(32)A/W`, `GetCharABCWidthsA/W`, `Set/GetMapMode`, `user32.dll!TabbedTextOutA/W`）を追加。
  - 非空白テキスト描画の最初の最大 10 回に限り `[GDI][TEXT] #N api=... pos=... color=... bkMode=... dib=... nonZeroPx=...` を出力する軽量診断ログを追加。

### Added
- **回帰防止テスト拡張**:
  - `HeadlessRenderBackend` に `TextureUpdateCount()` を追加。
  - `gdi_text_test.c` / `aetherwin_gdi_text` に `th07.exe` 実条件（`1024×65 16bpp top-down`, `height=28`, `"ＭＳ ゴシック"`, NUL パディング `count=64` の CP932 `"霊夢「まったく、春だっていうのに」"`）での `ppvBits` 非ゼロ書き込み検証、`GetDeviceCaps(LOGPIXELSY)==96`、および同一 D3D8 `A4R4G4B4` テクスチャへの 3 回 `LockRect`/`UnlockRect` 再アップロード（最終シアン画素 `(0,255,255,255)`）検証、`nonZeroPx > 0` 診断ログ検証を追加（`ctest` **15/15 PASS**）。

## [v0.4.11] - 2026-12-22

### Fixed
- **東方妖々夢 (`th07.exe`) ボス戦前会話ウィンドウの日本語セリフ非表示問題の根本修正（GDI/USER32 動的テキスト描画 & iOS CoreText パイプライン実装）**:
  - **根本原因**: `gdi32.cpp` の `TextOutA` が no-op スタブで、`CreateFontA` が高さ以外の属性（幅・太さ・斜体・文字セット・フォント名）を破棄し、`CreateFontIndirectA/W` / `SetBkColor` / `ExtTextOutA/W` / `GetGlyphOutlineA/W` / `GetTextExtentPoint32A/W` / `GetTextMetricsA/W` が未実装だった。また `user32.cpp` の `DrawTextA/W` も `DT_CALCRECT` 近似のみで `CreateDIBSection` バッファへピクセルを描画していなかったため、会話ウィンドウのテキストテクスチャが全ゼロ（空白）になっていた。
  - **プラットフォーム分離テキスト描画インターフェース (`core/`)**:
    - `backends.hpp` に `FontDesc` / `FontMetricsInfo` / `RasterizedText` / `RasterizedGlyph` / `ITextRasterizer` を追加し、`Emulator::SetTextRasterizer()` を接続。
    - 外部依存ゼロの純 C++20 フォールバック `SoftwareTextRasterizer`（ASCII 8×8 ビットマップ拡大・全角/半角幅・日本語記号/決定論的ストローク・太字/斜体/下線/取消線）を実装し、Windows ヘッドレス環境でも実ピクセル書き戻し・メトリクス検証を実現。
  - **GDI32 / USER32 完全実装 (`core/src/hle/gdi32.cpp`, `user32.cpp`)**:
    - `CreateFontA/W`, `CreateFontIndirectA/W`（CP932/UTF-16 フォント名・全属性保持）、`GetStockObject`（ストックフォント）、`GetObjectA/W`（`BITMAP`/`LOGFONT`）、`Set/GetTextColor`, `Set/GetBkColor`, `Set/GetBkMode`, `Set/GetTextAlign`, `TextOutA/W`, `ExtTextOutA/W`（`ETO_OPAQUE`/`ETO_CLIPPED`/`lpDx`）, `DrawTextA/W`（複数行・配置・`DT_CALCRECT`・実描画）, `GetTextExtentPoint(32)A/W`, `GetTextMetricsA/W`（56B/60B 厳密レイアウト）, `GetGlyphOutlineA/W`（Shift-JIS DBCS 対応、`GGO_METRICS`/`GGO_BITMAP`/`GGO_GRAY2/4/8_BITMAP`）, `PatBlt`, `Set/GetPixel`, `Get/SetDIBits`, `BitBlt`（サブ矩形・向き・bpp 変換・ROP 対応）を実装。
    - 32bpp / 24bpp / 16bpp（`X1R5G5B5`/`BI_BITFIELDS`）/ 8bpp / 1bpp DIB、トップダウン（負 `biHeight`）/ボトムアップ（正 `biHeight`）、4 バイトアラインストライド、ゲストメモリ直接書き戻し（`TranslateGuestPtrWritable`）、32bpp アルファ合成（`ALPHATEST` で描画文字が消えない保証）、および `GdiBitmap` RAII ヒープ解放に対応。
    - 初回実描画時に `[GDI][TEXT]` 診断ログを 1 回のみ出力。
  - **iOS ネイティブ `CoreTextRasterizer` (`ios/AetherWinApp/Backends/CoreTextRasterizer.*`)**:
    - CoreText / CoreGraphics を用いて Shift-JIS → UTF-16 デコード済みの日本語文字列・単一グリフを 8bit グレースケール `CGBitmapContext` へアンチエイリアス描画。
    - `ＭＳ ゴシック`/`MS Gothic` 等を `HiraginoSans-W3/W6`（フォールバック `HiraKakuProN-W3` / 日本語システム UI フォント）、`ＭＳ 明朝`/Serif 系を `HiraMinProN-W3/W6` へマッピングし、`CTFontCreateForString` で文字単位フォールバック・`CTFontRef` LRU キャッシュ（最大 64 件）を実装。`project.yml` に `CoreGraphics.framework` / `CoreText.framework` を追加し、`AetherWinBridge.mm` へ接続。

### Added
- **日本語 GDI テキスト描画回帰テスト追加**:
  - `tests/fixtures/gdi_text_test.c` および `aetherwin_gdi_text` スイートを追加し、CP932 `"霊夢「まったく、春だっていうのに」"` の 24bpp トップダウン `TextOutA`、32bpp ボトムアップ `OPAQUE` `DrawTextA`（`DT_CALCRECT` + `alpha==0xFF`）、16bpp `ExtTextOutA`、`GetGlyphOutlineA`（`'霊'` `0x97EC` `GGO_GRAY8_BITMAP` / `'A'` `GGO_BITMAP` / `GGO_METRICS`）、`GetTextExtentPoint32A`、`GetTextMetricsA`、`[GDI][TEXT]` ログ出力を検証（`ctest` **15/15 PASS**）。

## [v0.4.10] - 2026-12-22

### Fixed
- **東方妖々夢 (`th07.exe`) 静的 HUD 消失問題の根本修正（永続的内部バックバッファの導入）**:
  - **根本原因**:
    1. `core/src/hle/d3d_common.cpp` の `EnsureFrameBegun()` / `SetRenderTarget()` が `rb->BeginFrame(1, ...)`（`D3DCLEAR_TARGET`）、非フルスクリーン `Clear()` 経路が `rb->BeginFrame(3, ...)` を渡していたため、`ZBUFFER` のみクリア（`flags=0x2`）したフレームでもカラークリアフラグが立っていた。
    2. `ios/AetherWinApp/Backends/MetalRenderBackend.mm` が非オフスクリーン操作時に `CAMetalLayer` の一時 `drawable.texture` へ `MTLLoadActionClear` で直接描画していたため、`Present` を跨いで前フレームの静的 HUD（ダーティ矩形更新前提）が毎フレーム破棄され黒く消えていた。
  - **修正内容**:
    - `d3d_common.cpp` の `EnsureFrameBegun()` / `SetRenderTarget()` / 非フルスクリーン `Clear()` 経路を `rb->BeginFrame(0, ...)` に変更し、明示的な全画面 `D3DCLEAR_TARGET` クリア時のみカラークリアフラグを立てるよう修正。
    - `MetalRenderBackend` で全 D3D フレームを永続的な内部カラーバックバッファ（`offscreen_backbuffer_tex_`、`MTLStorageModePrivate`、解像度変更/`Init` 時のみ確保）へ `MTLStoreActionStore` で描画し、`MTLLoadActionClear` は初回作成時または `frame->clear_flags & 1U`（カラーは bit 0、深度は bit 1）が立っている場合のみ実行してそれ以外は `MTLLoadActionLoad` で保持。
    - `frame_seq`（`next_frame_seq_` / `last_rendered_frame_seq_`）で重複 VSync ティック時の再描画（二重アルファブレンド）を防止し、`Present` 時は `view.currentRenderPassDescriptor`（`MTLLoadActionDontCare`）へフルスクリーンクアッド 1 ドローでブリット表示。GDI フレームは従来どおり直接描画を維持。

### Added
- **回帰防止テスト追加**:
  - `HeadlessRenderBackend` に永続カラーバックバッファ（`persistent_color_fb_`）・`BeginClearFlagsHistory()`・`GetPersistentPixel()` を追加。
  - `tests/fixtures/persistent_bb_test.c` および `aetherwin_persistent_bb` スイートを追加し、フレーム 1 で `Clear(TARGET|ZBUFFER)`＋HUD/プレイ領域描画 → フレーム 2 で `Clear(ZBUFFER)` のみ＋プレイ領域/変化タイルのみ再描画した際に、フレーム 2 後も HUD 領域ピクセルが保持され、変化箇所のみ更新されることを検証（`ctest` **14/14 PASS**）。

## [v0.4.9] - 2026-12-21

### Fixed
- **東方星蓮船 (`th12.exe`) STG 領域（384×448）真っ黒問題の根本修正（D3D9 RenderTarget / StretchRect の GPU ネイティブ実装）**:
  - **根本原因**: `th12.exe` が 3D 背景・STG 描画を `640×480 X8R8G8B8` のオフスクリーンテクスチャ（`tex=7`, `tex=8`）へ `SetRenderTarget` / `StretchRect` で描画・転送した後、バックバッファを黒クリアして `SRC=ONE, DST=ZERO` で合成する構造に対し、`SetRenderTarget` が no-op、`GetRenderTarget` が常にダミーのバックバッファを返却、`StretchRect` が CPU `bb_rgba_` のみ参照して `copyWrites=0` となり、さらに `MetalRenderBackend` が `MTLTextureUsageRenderTarget` 未付与かつ単一レンダーパス構成だったため未書き込み（黒）テクスチャで上書きされていた。
  - **D3D9 HLE & コア**: `backends.hpp` に `D3DSetRenderTargetCommand` / `D3DStretchRectCommand` / `texture_has_alpha` と `IRenderBackend::SubmitSetRenderTarget` / `SubmitStretchRect` を追加。`d3d_common.cpp` / `d3d9.cpp` で `SetRenderTarget` (slot 37)、`GetRenderTarget` (slot 38)、`StretchRect` (slot 34)、`CreateRenderTarget` (slot 28 GPU テクスチャ確保)、`UpdateSurface` (slot 30)、`GetRenderTargetData` (slot 32) を実装し、RT 切り替え時のビューポート更新・`copy_write_count` 加算・フレーム跨ぎ RT 保持・`BeginFrame` クリア判定の安全化に対応。
  - **Metal マルチパス & `X8R8G8B8` アルファ修正**: `MetalRenderBackend` の全生成テクスチャに `MTLTextureUsageRenderTarget` を付与し、`SetRenderTarget` / `StretchRect` を含むフレームのみ遅延マルチパス切り替え（`depth_tex_cache_`、`offscreen_backbuffer_tex_`、`stretch_scratch_tex_` キャッシュ再利用で毎フレーム再確保・CPU リードバックゼロ、`th07.exe` 等の非使用タイトルは従来の高速 1 パス直描きを維持）。`Shaders.metal` の `fs_textured` に `u.tssAlpha.w` による `X8R8G8B8` 等の不透明アルファ（`A=1.0`）強制を追加。
- **未実装 D3D9 スタブ警告解消**:
  - `IDirect3DDevice9::EvictManagedResources` (slot 5) および `GetRasterStatus` (slot 19) を最小実装し、累計 366 回出ていたスタブ警告を解消。

### Added
- **回帰テスト強化**:
  - `th12_perf_test.c` / `aetherwin_th12_perf` に `640×480 X8R8G8B8` `D3DUSAGE_RENDERTARGET` 2 枚（`tex7` / `tex8`）のピンポン `SetRenderTarget` / `GetRenderTarget`・`StretchRect`（バックバッファ→テクスチャ）・`SRC=ONE, DST=ZERO` 再描画・`render_pass_count >= 3`・`texture_has_alpha == false`・`Slot_5` / `Slot_19` スタブ警告 0 件の検証を追加（`ctest` **13/13 PASS**）。

## [v0.4.8] - 2026-12-21

### Fixed
- **JIT キャッシュの異常な頻繁フラッシュ修正（`jitFlushes=706` → 0）**:
  - **根本原因**: `Emulator::RunWorkerSlice` が `cpu_.RunUntil(ip, sentinel, 200000)`（`count > 0`）を呼ぶ一方、メインスレッドは `count == 0` で実行していたため、Unicorn（`uc.c`）が BGM ワーカースレッド復帰のたびに `UC_HOOK_CODE`（`count_hook`）を装着し、直後のメインスレッド復帰時に `uc->tb_flush(uc)` で 32MB JIT キャッシュを毎秒約 4 回全破棄していた。
  - **修正**: `RunWorkerSlice` から `max_insns > 0` を撤廃し、`count=0`＋HLE ステップ上限（256）＆壁時間バジェット（4ms）による協調イールドへ変更。`CpuEngine::CountHookRunCount()` で回帰を防止（ローカル検証で `aetherwin_d3d8_tex_audio` が `0.76s → 0.12s` に高速化）。
- **`frameMs` の未計測区間（7〜10ms/frame）特定・解消 & iOS スレッドペーシング改善**:
  - `[PERF]` の計測粒度をナノ秒化（`frame_d3d_ns_`, `frame_worker_ns_`, `frame_guest_sleep_ns_`）し、`frameMs` の全内訳（`cpuEmu`, `d3d`, `worker`, `gSleep`, `pacing`）とピークフレーム時間 `maxMs` を追加して合計が `frameMs` と一致するよう修正。`MetalRenderBackend` の `metalEncode` もナノ秒丸めに統一。
  - `AetherWinBridge.mm` の `_emuThread` に `QOS_CLASS_USER_INTERACTIVE` を設定し、`std::this_thread::sleep_until` を Darwin `mach_wait_until()` へ置換（遅延追従リセットも `16667us` 上限へ短縮）。`kernel32.cpp` の D3D 実行時 `Sleep(1)` を `500us → 250us` へ短縮。
- **DirectSound ミキサーのクリッピング根絶（`clips=28152` → 0 付近）**:
  - `core/src/hle/dsound.cpp` の `MixActiveBuffersFloat` にステレオリンク型ピークリミッター（`ApplyStereoPeakLimiter`、即時アタック / 120ms リリース / シーリング `0.82f`）とベースヘッドルーム `0.60f` を導入。BGM＋複数 SE 同時発音時も音量を不自然に下げすぎずソフトクリップ閾値（`0.85f`）手前に収め、`underruns=0` を維持。
- **`[INPUT][TRACE]` 毎フレーム出力抑制 & Z キー（`0x2C`）トグル修正**:
  - `InputProfile.presetDefault(.touhouStg)` のデフォルト `turboButtons: ["DIK_Z"]` が `IOSInputBackend` で毎フレーム ON/OFF 反転していた不具合を修正し、デフォルトを `[]` に変更＋既存プロファイル（スキーマ v1）の自動マイグレーションを実装。併せてターボ自体をポーリング回数基準から時間基準（約 15Hz: 33ms ON/OFF）へ修正。
  - `EmulatorConfig::verbose_input_trace`（デフォルト `false`）および `IOSInputBackend::verbose_trace_`（デフォルト `false`）を導入し、通常実行時の `[INPUT][TRACE]` 出力を完全停止。

### Added
- **回帰テスト強化**:
  - `aetherwin_d3d8_tex_audio` に `CountHookRunCount() == 0` アサーションを追加。
  - `aetherwin_th12_perf` に 7 ボイスフルスケール正弦波ミックスに対する `ApplyStereoPeakLimiter` の `clips == 0`・`RMS > 0.25` テスト、デフォルト `verbose_input_trace=false` 時の `[INPUT][TRACE]` 0 件確認、拡張 `[PERF]`（`maxMs`/`worker`/`gSleep`/`pacing`）検証を追加。

## [v0.4.7] - 2026-12-21

### Fixed
- **東方星蓮船 (`th12.exe`) 起動直後クラッシュ修正 & 不足 41 IAT 完全実装**:
  - `d3dx9_40.dll!D3DXMatrixLookAtLH`（4引数 / 16B）・`D3DXMatrixPerspectiveFovLH`（5引数 / 20B）・`user32.dll!DialogBoxParamA`（5引数 / 20B）等の未実装スタブによる `ESP` スタック破壊→`FETCH_UNMAPPED addr=0x1` を根本解消。
  - `HleDispatcher::NormalizeDllName` で `d3dx9_*` を `"d3dx9.dll"` へ共通ルーティングし、全 17 関数（行列/ベクトル演算 12 関数：`D3DXVec3ProjectArray` 9引数/36B含む、テクスチャ/サーフェス 5 関数：`D3DXCreateTextureFromFileInMemoryEx` 15引数/60B含む）を実装。
  - 外部依存ゼロの純 C++20 インメモリ画像デコーダ（`core/src/image_decoder.cpp`：PNG [RFC1950/1951 inflate + 全5フィルタ + Adam7], BMP [1/4/8/16/24/32bit BI_RGB/BI_BITFIELDS], baseline JPEG [SOF0/SOF1 8×8 IDCT], TGA [非圧縮/RLE], `ApplyColorKeyAndBlitRgba`）を追加。
  - `user32.dll` 不足 7 関数（`DialogBoxParamA/W`, `EndDialog`, `GetDlgItem`, `IsDlgButtonChecked`, `FindWindowA/W`, `SetForegroundWindow`, `DrawTextA/W`）および `kernel32.dll` 不足 17 関数（`GetUserDefaultLCID`, `SetConsoleCtrlHandler`, `CreateProcessA`, `GetExitCodeProcess`, PE `.rsrc` 走査による `FindResourceA/W`〜`SizeofResource`, `FormatMessageA`, `IsValidCodePage`, `FatalAppExitA`, `EnumSystemLocalesA`, `IsValidLocale`, `GetLocaleInfoW`, `WriteConsoleA/W`）を実装。
  - `d3d9.cpp` の不足スロット（`Reset` リサイズ、`GetBackBuffer` 詳細設定、`CreateRenderTarget`(28)、`UpdateTexture`(31)、`StretchRect`(34)、`CreateOffscreenPlainSurface`(36)、`SetRenderTarget`(37)、`GetRenderTarget`(38)、`GetTexture`(64)、`GetTextureStageState`(68)、`GetSamplerState`(70)）および `LockRect`/`UnlockRect`（standalone/backbuffer/`pRect`/`D3DLOCK_READONLY`/直接ポインタ/`rgba_cache`）を実装・修正。
- **ゲーム進行に伴う FPS 経時低下の根本修正**:
  - **ログ・SwiftUI 再描画・I/O 負荷排除**: `AetherWinBridge.mm` の毎ログ `dispatch_async(dispatch_get_main_queue())` および定期ログ（`[PERF]`/`[AUDIO]`/`[D3D]`）の `fsync()` を撤廃し、固定 200 行リングバッファ＋`recentLogLines` を `GameScreenView` で `showLogs == true` 時のみポーリング化。`user32.cpp` の `msg_queue` 上限を 256 件、`user32.cpp` / `IOSInputBackend.mm` の `[INPUT][TRACE]` をセッションあたり 32 件に制限。
  - **D3D8/D3D9 → Metal / ヒープ / COM / DirectSound8 リーク解消**: `D3DTextureImpl` / `D3DBufferImpl` / `D3DSurfaceImpl` に `Emulator::LifetimeToken()` ガード付き RAII デストラクタを導入し、`Release()` 時に `DestroyTexture`・`FreeHeap`・`DecrementActiveTextures` を確実に実行。`MemoryManager` を best-fit コアレッシング free-list ヒープ（1 MiB 単位拡張）＋ `FreeCom` スロット再利用へ刷新し、`ComObjectStore::Release()` で COM スロットを回収。`dsound.cpp` の `SharedPcmBuffer` RAII `FreeHeap` および `IDirectSoundBuffer::Release` 時の `st->buffers` からの削除を実装し、死んだボイス走査の単調増加を解消。終了済み `GuestThread` のスタック・コンテキスト解放と `worker_snapshot_` 再利用を追加。
  - **Obj-C 一時オブジェクト蓄積防止**: `MetalRenderBackend::RenderToMTKView:` および `AetherWinRunner` の `_emuThread` 毎フレームに `@autoreleasepool` を追加。

### Added
- **Unicorn JIT / メモリ経時監視カウンタ**:
  - `scripts/patch_unicorn_ios_jit.py` に `uc_ios_get_jit_stats(used_bytes, total_bytes, flush_count)` を冪等追加し、`AetherWinBridge.mm` から `task_vm_info` の `phys_footprint` とともに `Emulator::SetRuntimeStatsCallback` へ接続。`[PERF]` 行に `activeTex`, `metalBufs`, `audioBufs`, `jitUsedMB`, `jitFlushes`, `rssMB` を追加。
- **テスト追加**:
  - `tests/fixtures/th12_perf_test.c` および `aetherwin_th12_perf` スイートを追加（PNG/BMP デコード単体、free-list ヒープ結合・`FreeCom` 再利用、全 41 IAT 実装確認、PNG ColorKey 検証、125 フレーム D3D9 テクスチャ/VB/DirectSound/Heap 生成・解放ループ後のリーク不在＆拡張 `[PERF]` 出力を検証、`ctest` **13/13 PASS**）。

## [v0.4.6] - 2026-12-15

### Changed / Performance
- **Metal レンダリング / D3D8 変換パイプライン高速化**:
  - `MetalRenderBackend` に 3 重バッファリング（`dispatch_semaphore_t(3)` + `addCompletedHandler`）および事前確保済み 4 MiB/スロットの動的リングバンプアロケータ（`RingBumpAllocator`）を導入し、定常描画時のフレームあたり `MTLBuffer` 新規確保（`bufAllocs`）をゼロ化。
  - `FrameOps` ダブルバッファリング＋ポインタ/容量リサイクルにより毎フレームの `D3DDrawCommand` ディープコピーを排除。
  - `CanBatchDrawCommands` / `TryAppendBatchedDraw` により、同一ステート・テクスチャで連続する互換 `TriangleList` 描画を自動バッチング。
  - PSO / DepthStencil / Sampler / Cull / Viewport / Scissor / Texture のエンコーダ側ダーティチェックで冗長な Metal ステート設定呼び出しをスキップ。
  - `MTKView` の `framebufferOnly = YES` 有効化および `contentScaleFactor` 上限 `2.0` 制限により過大な Retina フィルレート負荷を削減。
- **Unicorn JIT / HLE ホットパス最適化**:
  - `MemoryManager` を `uc_mem_map_ptr`（16KB アラインホストメモリ）＋ 2 スロット MRU キャッシュで高速化し、`TranslateGuestPtr` / `TranslateGuestPtrWritable`（実行ページへの書き込みは TB 無効化維持のため除外）による直接ホストメモリアクセスへ移行。
  - `D3DDeviceState::ParseVertices` / `DrawIndexedPrimitive*` を全頂点・インデックス一括読み出し＋再利用スクラッチバッファ化し、`render_states_`（256 要素）および `tss_states_`（8×36 要素）をフラット配列化、トレース文字列フォーマットを初回フレーム限定ガード。`D3DLOCK_READONLY`（`0x10`）時の `UnlockRect` 不要アップロードをスキップ。
  - `CpuEngine` の直近 64 件 HLE 履歴をアロケーションゼロの POD リングバッファ（`HleCallRecord`）＋ `std::deque<StubEntry>` ポインタ安定保持へ刷新。`Emulator` に `ComObjectStore` ポインタキャッシュを追加し、`dinput8` ジョイスティック状態書き込みを 80B 一括化。
  - 実時間モード時のメインスレッド `Sleep` に上限付き実スリープ/yield（`1ms -> 500us`）を入れ 100% ビジースピンとサーマルスロットリングを解消（テスト向け `deterministic_clock` 時は待機ゼロを維持）。`AetherWinRunner` のフレームループをドリフトなし 16667us デッドラインペーシングへ改善。
- **DirectSound8 ロック競合解消**:
  - `SoundBufferImpl` に `std::atomic` な `cached_play_bytes` / `cached_write_bytes` を導入し、`GetCurrentPosition` を完全ロックフリー化（ミキサー更新と同期）。`Unlock` の都度 `std::vector` 確保を廃止。

### Added
- **軽量フレームプロファイラ `[PERF]`**:
  - `PerfReporter`（120 フレームまたは 2.0 秒ごとに 1 行出力）を実装し、`fps`, `frameMs` (`cpuEmu`, `d3d`, `metalEncode`, `presentWait`), `draws`, `verts`, `psoSwitches`, `bufAllocs`, `hleCalls`, `ucReads` を出力。`LogViewerView` での強調表示と同期フラッシュに対応。
- **テスト追加**:
  - `tests/fixtures/perf_opt_test.c` および `aetherwin_perf_opt` スイートを追加（`RingBumpAllocator`・連続描画バッチング＆PSO/Samplerキー・`MemoryManager::TranslateGuestPtr`・125 フレーム実行での `[PERF]` 出力およびゼロアロケーション HLE 履歴ダンプを検証、`ctest` **12/12 PASS**）。

## [v0.4.5] - 2026-12-15

### Fixed
- **1面 3D 背景の破損修正（D3D8/9 → Metal）**:
  - `D3DTS_TEXTURE0`〜`TEXTURE7` の 4×4 テクスチャ変換行列および `D3DTSS_TEXTURETRANSFORMFLAGS`（`D3DTTFF_DISABLE` / `COUNT1` / `COUNT2` / `COUNT3` / `COUNT4` / `D3DTTFF_PROJECTED`）を D3D8/9 ステートとして保持し、`MetalRenderBackend` の `FrameUniforms` 経由で `vs_3d_mvp` / `fs_textured` シェーダーへ適用（`D3DFVF_XYZRHW` 2D 描画には非適用、行ベクトル基準 row 2 オフセット平行移動 `[u, v, 1, 0] * texMat` に準拠、`SetTransform(TEXTURE0)` の `[D3D][STUB]` を解消）。
  - `D3DDeviceState` の `EmitBackbufferQuadIfNeeded()` をダーティフラグ `bb_dirty_` 管理へ変更し、`CopyRects` や `IDirect3DSurface8::LockRect`/`UnlockRect` によるバックバッファ書き換えが発生していないフレーム（1面 3D 描画＋`Clear(ZBUFFER)` のみのフレーム等）で古い 2D メニュー背景が毎フレーム裏側に上書き残留する不具合を根本解消。併せて `IDirect3DSurface8::UnlockRect`（バックバッファ直接ロック）時にゲストロックバッファから直接変換するよう修正。
  - 3D 描画の `mv`（`WORLD * VIEW`）行列および `D3DRS_RANGEFOGENABLE` を `FrameUniforms` へ転送し、`vs_3d_mvp` でビュー空間深度（`abs(viewPos.z)` / `length(viewPos.xyz)`）を用いた頂点・テーブルリニアフォグ（`D3DFOG_LINEAR`）および `D3DTA_TFACTOR`（`COLOROP` / `ALPHAOP`）が正しく適用されるよう修正。
- **DirectSound8 / iOS オーディオの音質崩壊・BGM ストリーミング停止の根本修正**:
  - **ストリーミング再生 & 協調型マルチスレッド実行**: ゲスト側 BGM ストリーミングスレッドが利用する `IDirectSoundNotify`（`QueryInterface(IID_IDirectSoundNotify)` + `SetNotificationPositions`）、`CreateThread` / `ExitThread` / `SuspendThread` / `ResumeThread` / `WaitForSingleObject` / `WaitForMultipleObjects` / `MsgWaitForMultipleObjects` / `PostThreadMessageA/W` / `_beginthread` / `_beginthreadex` / `timeSetEvent` を協調スケジューリングで実装。ホスト側 `SharedPcmBuffer` へ `Unlock` 時に即時同期（2 分割ラップアラウンド・`DSBLOCK_FROMWRITECURSOR` 対応）し、オーディオコールバックからの `uc_mem_read` を排除しつつ、`GetCurrentPosition`（`nBlockAlign` 境界・15ms 先読み write カーソル）と通知イベントをリアルタイム同期。
  - **音割れ・歪み・二重進行の根絶**: `AVAudioBackend` でハードウェア実サンプルレート（48kHz 等）と 8ms バッファ長を自動検出し、ゼロアロケーション＆ノンブロッキングの `AVAudioSourceNode` プル再生を実装。`IAudioBackend::IsRealtimePull()` により `Present()` 時の `PumpDirectSoundFrame` によるカーソル二重進行を廃止。
  - **リサンプリング・音量・パン・ソフトクリップ**: 実出力レート基準の分数位相リサンプリング（モノラル→ステレオ変換含む）、`SetVolume` ミリベル→リニアゲイン変換（`pow(10, vol/2000)`）、`SetPan` パンニング、2.5ms デクリック・フェードイン/フェードアウト、Float32 ミキシング（ヘッドルーム `0.70` + `tanh` ソフトクリッパー）を実装。
- **診断ログ `[AUDIO][STATS]` & ログ UI**:
  - `CreateSoundBuffer`・初回 `Play`・`SetNotificationPositions`・再生中 5 秒間隔で `[AUDIO][STATS]`（アクティブボイス数・フォーマット・位置・アンダーラン・クリップ・`hwRate`）を出力し、`LogViewerView` に `AUDIO` フィルタを追加。

### Added
- **テスト追加**: `tests/fixtures/d3d8_tex_audio_test.c` および `aetherwin_d3d8_tex_audio` スイート（`TEXTURE0` UV 変換行列、`D3DFOG_LINEAR`、`SetVolume`/`SetPan`/ソフトクリップ、`bb_dirty_` バックバッファ制御、`IDirectSoundNotify`＋`CreateThread`＋2 分割ラップアラウンド `Lock`/`Unlock` による BGM ストリーミング更新を検証、`ctest` **11/11 PASS**）。

## [v0.4.4] - 2026-12-15

### Added
- **D3D8 → Metal 1フレーム完全詳細ダンプ（`[D3D][DUMP]`）機能**:
  - **自動＋手動トリガー**:
    1. 初回の非 RHW 3D 描画（`D3DFVF_XYZ` かつ `D3DFVF_XYZRHW` なし）が呼ばれたフレームを自動で 1 フレーム丸ごとダンプ（`reason=AUTO_FIRST_3D_XYZ`、同一フレーム先頭からの先行コマンドも含めて出力）。
    2. `ActiveTextures` が 20 以上に到達した後の最初のフルフレームを自動で 1 フレーム丸ごとダンプ（`reason=AUTO_ACTIVE_TEXTURES_GE_20`）。
    3. 手動トリガー（`Emulator::RequestD3DFrameDump()` / `AetherWinRunner.requestD3DFrameDump()`）による次フレーム 1 フレーム丸ごとダンプ（`reason=MANUAL`）。通常フレームでは文字列整形・ログ出力の負荷をゼロに抑制。
  - **記録内容（フレーム開始〜`Present`）**:
    - `Clear`（`count`, `flags`, `color (0xAARRGGBB)`, `z`, `rects`, `effRects`, Metal 発行有無 `metalIssued`）、`CopyRects` / `UpdateTexture` / `SetRenderTarget`（元・先サイズ、フォーマット、矩形）、`SetViewport`、`SetTransform` / `MultiplyTransform`（`WORLD`/`VIEW`/`PROJECTION`/`TEXTURE0` 等と 4×4 行列 16 要素）。
    - 全 Draw コール（`DrawPrimitive`, `DrawPrimitiveUP`, `DrawIndexedPrimitive`, `DrawIndexedPrimitiveUP`）の `pt`・`primCount`・`fvf`（16進＋`RHW`/`3D_XYZ`）・`stride`・`vb/ib` 状態、バインド中 `tex0`（ID・サイズ・D3Dフォーマット・Metalフォーマット `RGBA8Unorm`・`LockRect`/`UnlockRect`/`CopyRects` 書き込み回数・`NULL`/抑制判定）、主要 RenderState（`ZENABLE`, `ZWRITEENABLE`, `ZFUNC`, `CULLMODE`, `ALPHABLENDENABLE`, `SRCBLEND`, `DESTBLEND`, `BLENDOP`, `ALPHATESTENABLE`, `ALPHAREF`, `ALPHAFUNC`, `LIGHTING`, `FOGENABLE`, `FOGCOLOR`, `FOGSTART`, `FOGEND`, `FOGTABLEMODE`, `FOGVERTEXMODE`, `FOGDENSITY`, `TEXTUREFACTOR`）、Stage 0 TextureStageState（`COLOROP`, `COLORARG1`, `COLORARG2`, `ALPHAOP`, `ALPHAARG1`, `ALPHAARG2`, `ADDRESSU`, `ADDRESSV`）、先頭 4 頂点の実データ（`pos`, `diffuse`, `uv`）および非 RHW 3D 頂点の `W*V*P` 変換後 `clip` / `ndc` 座標。
    - フレーム末尾サマリ（総 Draw 数・RHW Draw 数・非 RHW 3D Draw 数・内部バックバッファ Draw 数・`Clear` 回数・`MetalRenderBackend::GetLastFrameStats()` による Metal クリア/描画/レンダーパス/エンコーダ数・深度有無・ドロワブル解像度）。
- **未実装・スキップ D3D8 COM メソッド可視化（`[D3D][STUB]`）**:
  - `IDirect3DDevice8`（全 98 スロット）、`IDirect3DTexture8`、`IDirect3DSurface8`、`IDirect3DVertexBuffer8`/`IndexBuffer8` に正式な DX8.1 メソッド名を付与し、未実装スタブ・スキップ・未対応機能（`SetMaterial`, `SetLight`, `LightEnable`, `SetRenderTarget`, `SetTransform(TEXTURE0)` 等）呼び出し時に重複抑止＋件数集約付きの `[D3D][STUB]` を出力。
- **iOS 手動ダンプ UI（`GameScreenView` / `LogViewerView` / `AetherWinBridge`）**:
  - ゲーム上部ツールバー、ライブ診断ログドロワー、および `LogViewerView` に「**1フレーム詳細ダンプ**」ボタンを追加し、`.txt` セッションログへ即座に同期書き出し。
- **テスト追加**:
  - `tests/fixtures/d3d8_frame_dump_test.c` および `aetherwin_d3d8_frame_dump` スイートを追加（`AUTO_FIRST_3D_XYZ`・`AUTO_ACTIVE_TEXTURES_GE_20`・`MANUAL` の 3 トリガー、4 種 Draw コール、`clip`/`ndc`、`[D3D][STUB]` 集約を検証、`ctest` **10/10 PASS**）。

## [v0.4.3] - 2026-12-15

### Fixed
- **Stage 1 3D 描画・クリア・フォグ・未バインドテクスチャ修正（D3D8/D3D9 → Metal）**:
  - `IDirect3DDevice8::Clear`（Slot 36）/ `IDirect3DDevice9::Clear`（Slot 43）で矩形配列（`pRects`）およびビューポートクリップ領域を処理し、`SubmitClear` 命令として `MetalRenderBackend` へ転送（かつバックバッファキャッシュ領域も同期クリア）することで、サブビューポート／矩形指定クリア時に前画面の残像が消えない不具合を解消。
  - `MetalRenderBackend` で `MTKView` の `depthStencilPixelFormat = MTLPixelFormatDepth32Float` を有効化し、`MTLDepthStencilState`（`ZENABLE` / `ZWRITEENABLE` / `ZFUNC`）と `MTLCullMode`（`D3DRS_CULLMODE` + 時計回り表面判定）、さらに非 RHW 3D 描画時のビューポート連動 `MTLScissorRect` を適用。
  - `Shaders.metal` で `D3DRS_FOGTABLEMODE` / `D3DRS_FOGVERTEXMODE` / `D3DRS_FOGDENSITY`（`LINEAR` / `EXP` / `EXP2`、遠近透視時は `pos.w`、正射影時は深度）を実装し、`fogTableMode == 0 && fogVertexMode == 0` 時に誤って白/灰色フォグがかかる問題を修正。
  - `D3DFVF_TEX1` を含まない FVF 描画でバインド済みテクスチャを解除（`texture = 0`）し、`fs_untextured` で `D3DTA_TEXTURE` 参照時に偽の白 `(1,1,1)` テクスチャを合成しないよう修正（`D3DTA_DIFFUSE` / `D3DTA_TFACTOR` の評価に対応）。また `CreateTexture` 時の GPU テクスチャメモリをゼロ初期化。
  - 3D 非 RHW 描画の初回 3 フレーム向け `[D3D][TRACE]`（行列・ビューポート・Z/Cull・Fog・TSS0・クリップ座標）および `IDirect3DDevice8::GetTexture`（Slot 60）を追加。
- **ゴースト入力・押しっぱなし修正（Win32 入力 HLE + iOS 仮想パッド）**:
  - `dinput8.cpp` で `DIJOYSTATE` 全 6 軸（`lX..lRz`）・スライダー・全 4 POV（`0xFFFFFFFF` ニュートラル）に `DIPROP_RANGE`（デフォルト `0..65535` → 中央 `32767`、`-1000..1000` → `0`）と `DIPROP_DEADZONE` を軸別適用し、`EnumObjects` および `EnumDevices` の未接続時 0 件応答を実装。
  - `winmm.cpp`（`joyGetNumDevs` / `joyGetDevCapsA/W` / `joyGetPos` / `joyGetPosEx`）で未接続時の `JOYERR_UNPLUGGED` 応答、トリガ／Z 軸ニュートラル `32767` 返却、および `0.15` デッドゾーンを適用。`xinput.cpp` の未接続/ニュートラル処理および `user32.cpp!GetKeyboardState` のバッファゼロクリア＋単一取得を修正。
  - `IOSInputBackend` で `keyboard_map_mode_` 時／仮想パッド未使用時のダミージョイスティック報告を抑止、`0.15` 最小デッドゾーン、`GCKeyboard` / `GCController` 切断時クリア、`ReleaseAll()` を実装。
  - `GameScreenView.swift` の仮想パッド／ボタンを UIKit マルチタッチ `UIView`（`touchesCancelled`・領域外ドラッグ離脱・`scenePhase` 非アクティブ／ポーズ／ログ・設定オーバーレイ表示時の `releaseAllInputs()` 呼び出し）へ刷新。
  - 状態変化時のみ出力する `[INPUT][TRACE]` ログおよび `LogViewerView` の `INPUT` フィルタカテゴリを追加。

### Added
- **テスト追加**: `tests/fixtures/d3d8_3d_input_test.c` および `aetherwin_d3d8_3d_input` スイート（D3D8 3D 行列・サブ矩形クリア・Z/Cull・フォグ・TSS・非テクスチャ FVF・`dinput8` / `winmm` / `xinput` / `user32` ニュートラル値と `[INPUT][TRACE]` 状態変化限定ログ検証）を追加（`ctest` **9/9 PASS**）。

## [v0.4.2] - 2026-12-15

### Fixed
- **x87/SSE FPU 制御ワード初期化 & `RaiseException(0xC000008F)` 無限発生の根絶**:
  - `CpuEngine::EnableSse()` / `ResetFpuState()` で `UC_X86_REG_FPCW = 0x027F`（全 6 例外マスク有効）・`FPSW = 0`・`FPTAG = 0xFFFF`（全スタック空）・`MXCSR = 0x1F80` を初期化し、Unicorn `reg_reset` の `fpuc = 0` に起因する `STATUS_FLOAT_INEXACT_RESULT` (`0xC000008F`) 連発を根本解消。
  - `IDirect3D8::CreateDevice` / `IDirect3D9::CreateDevice` で `D3DCREATE_FPU_PRESERVE` 無指定時に FPU マスクを `0x027F` / `0x1F80` へ再設定。
  - `ucrtbase` HLE に `_control87` / `_controlfp` / `_controlfp_s` / `_fpreset` / `_statusfp` / `_status87` / `_clearfp` / `_clear87` を実装。
  - `kernel32!RaiseException` に呼び出し元 IP・`fcw`・`mxcsr` 記録と `LogOnceOrCount` によるスロットリング集約を導入。
- **D3D8 テクスチャ形式・再ロック保持 & 2D/3D 描画パイプライン修正**:
  - `CopyRects` → `LockRect` 時のゲストロックバッファ再同期（`ConvertRgba8888ToTextureFormat`）およびクロスフォーマット `CopyRects`、ミップレベル > 0 バリデーション、`UpdateTexture`（Slot 29）、`GetDevice`、`CheckDeviceFormat` 厳密化、追加ピクセル形式（`X4R4G4B4`/`A8`/`L8`/`A8L8`/`A8B8G8R8`/`X8B8G8R8`）を実装。
  - `D3DDeviceState` に `fog_start`/`fog_end` 転送、`SetTextureStageState` / `GetTextureStageState`、`D3DRS_TEXTUREFACTOR`、`D3DRS_ALPHAFUNC`、`D3DRS_BLENDOP`、`MultiplyTransform`、および `ComputeFvfStride` / `ParseVertices` の `0x00E` マスク判定を実装。
  - `MetalRenderBackend.mm` / `Shaders.metal` で `drawable.texture` 実サイズベースの `MTLViewport` / `MTLScissorRect` 設定、Stage 0 テクスチャステージ合成、`eval_alpha_test`、`D3DBLEND` 全係数と `ADDRESSU`/`ADDRESSV` サンプラーキャッシュに対応。
- **時間進行 & D3D フレーム境界ペーシング修正**:
  - `Emulator::AdvanceVirtualClockMs` を `deterministic_clock` 時のみ有効化し、D3D デバイス有効時は `PeekMessage` 空時や `Sleep` で余計な `NotifyFrameBoundary()` スリープを挟まないよう修正。

### Added
- **テスト追加**: `tests/fixtures/fpu_d3d8_fix_test.c` および `aetherwin_fpu_d3d8` スイート（FPU 例外マスク、`D3DFMT_A4R4G4B4` 変換・再ロック、`XYZRHW` 座標変換、TSS/Fog/RaiseException スロットリング検証）を追加。

## [v0.4.1] - 2026-12-15

### Fixed
- **D3D8 サーフェス転送 & バックバッファ背景描画**:
  - `IDirect3DDevice8::GetBackBuffer`（Slot 16）がデバイスと紐づいたバックバッファサーフェスを返すよう修正し、`CopyRects`（Slot 28）で `ImageSurface`/`TextureSurface` → `BackBuffer`（タイトル背景・ロード画面を毎フレーム先頭のフルスクリーンクアッドとして Metal 描画）、`ImageSurface` → `TextureSurface`（RGBA8888 変換 & 即時 `UpdateTexture`）、および `GetSurfaceLevel` 経由 `LockRect`/`UnlockRect` によるテクスチャ更新を完全実装。
  - `Clear`（`d3d8.cpp` Slot 36 / `d3d9.cpp` Slot 43）で `D3DCLEAR_TARGET` を伴わない Z バッファ専用クリア（`D3DCLEAR_ZBUFFER`）や矩形指定クリア時に既存 `staging_cmds_` とバックバッファが消去されて毎フレーム DrawCalls=1 しか残らなかった不具合を解消。
  - `MetalRenderBackend.mm` で 4KB 超頂点バッファ向け `newBufferWithBytes:` + `setVertexBuffer:` 経路と `is_2d_rhw` 時の仮想解像度ビューポート補正を追加。
- **D3D8/D3D9 プリミティブ展開 & フォーマット補正**:
  - `ExpandTrianglesIfNeeded` のインデックス基準ループを修正し、`D3DPT_TRIANGLESTRIP` (5)・`D3DPT_TRIANGLEFAN` (6) を `TriangleList` へ展開。`DrawIndexedPrimitive` へ `BaseVertexIndex` と `max_index` 対応を反映。
  - `D3DFVF_DIFFUSE` 未含頂点の白 `(1,1,1,1)` デフォルト維持、および `X8R8G8B8`/`R5G6B5`/`X1R5G5B5` の RGBA 変換時 `A=255` 設定を検証・保証。

### Added
- **不足スロット & Win32 API 補完**:
  - `IDirect3DDevice8::ResourceManagerDiscardBytes`（Slot 5）, `CreateRenderTarget`（Slot 25）, `IDirect3DTexture8/9` の `SetPriority`（Slot 7）・`PreLoad`（Slot 9）, `kernel32.dll!SetEnvironmentVariableA/W` を実装。
- **初回テクスチャ有効フレーム詳細トレース & `.txt` ログ出力**:
  - `ActiveTextures > 0` 到達後の初回フレームにおける `Clear`/`CopyRects`/`DrawPrimitive`/`DrawPrimitiveUP`/`DrawIndexedPrimitive` 内訳（`[D3D][TRACE]`）を追加。
  - `SessionLogger` と `LogViewerView` の出力・共有拡張子を `.txt`（`<ExeName>_YYYYMMDD_HHMMSS.txt` / `latest.txt`）へ変更。
- **テスト追加**: `tests/fixtures/d3d8_render_test.c` および `aetherwin_d3d8_render` スイートを追加（`ctest` 7/7 PASS）。

## [v0.4.0] - 2026-12-15

### Added
- **自動セッションログ書き出し & ネイティブクラッシュ記録 (`SessionLogger` / `AetherWinBridge.mm`)**:
  - ゲーム起動ごとに `Documents/Logs/<ExeName>_YYYYMMDD_HHMMSS.log` と `Documents/Logs/latest.log` を生成・同期書き出し（最新 20 セッションを自動ローテーション保持）。
  - `NSSetUncaughtExceptionHandler` および `SIGSEGV`/`SIGBUS`/`SIGABRT`/`SIGILL` シグナルハンドラを導入し、クラッシュ直前の簡易バックトレースを `latest.log` / セッションログ末尾へ `fsync` 追記する機構を追加。
  - `LibraryView` のスキャン除外フォルダ一覧（`reservedDocsFolders`）へ `"logs"` を追加。
- **コア診断トレーシング強化 (`core/`)**:
  - `[BOOT]` ヘッダ（Exe パス・アーキテクチャ・`ImageBase`・`EntryPoint`・JIT 状態）をロード時に出力。
  - 重複抑制・件数集約付きの構造化ログ（`[VFS][MISS]`, `[HLE][MISS]`, `[HLE][WARN]`/`[COM][WARN]` + 呼び出し元 IP、`[DIAG][SUMMARY]`）を追加。
  - D3D8/D3D9 の `CreateDevice`, 初回 `CreateTexture`/`BeginScene`/`Present` および 60 フレーム毎の描画サマリ `[D3D][STATS]` を追加。
  - `ExitProcess` / `CPU FAULT` 時の全レジスタ（x86/x86_64）・スタック上位 16 ワード・直近 64 件 HLE/COM 履歴ダンプを追加。
- **アプリ内ログビューア & 1 タップ共有 UI (`LogViewerView.swift`)**:
  - `LibraryView` ツールバーおよび `GameScreenView` HUD / ログドロワーからログ一覧表示、カテゴリフィルタ（`ALL` / `WARN+ERR` / `VFS` / `D3D`, `CustomSegmentedControl` 使用）、全文コピー、`ShareLink` による `.log` 共有に対応。
- **テスト追加**: `tests/fixtures/diag_log_test.c` および `aetherwin_diag` スイートを追加（`ctest` 6/6 PASS）。

## [v0.3.0] - 2026-12-15

### Added
- **D3D8 / D3D9 COM vtable 全スロット引数厳密化 & `IDirect3DSurface8` 実装**:
  - `IDirect3DDevice8` 全 98 スロット（`CreateDepthStencilSurface=6`, `CopyRects=6` 含む）および `IDirect3DTexture8` / `IDirect3DSurface8` / `IDirect3DVertexBuffer8` / `IDirect3DIndexBuffer8` / D3D9 補助インターフェースに正確な 32bit `stdcall` 引数個数テーブルを適用。
  - `IDirect3DDevice8` の `GetDirect3D`(6), `GetDeviceCaps`(7, 212B `D3DCAPS8`), `GetDisplayMode`(8), `GetCreationParameters`(9), `SetCursorProperties`(10), `GetBackBuffer`(16), `CreateImageSurface`(27), `CopyRects`(28), `SetViewport`(40), `GetViewport`(41) 等および `IDirect3DSurface8`（`GetDesc`/`LockRect`/`UnlockRect`）を実装。
- **Win32 / GDI / OLE32 / WinMM 43 API 追加実装（東方妖々夢 `th07.exe` IAT 対応）**:
  - `user32.dll`: `SystemParametersInfoA`, `GetForegroundWindow`, `GetWindowThreadProcessId`, `AttachThreadInput`, `SetActiveWindow`, `SetTimer`, `KillTimer`, `SetKeyboardState`, `WINNLSEnableIME`, `PostThreadMessageA`, `MsgWaitForMultipleObjects`, `SetCursor`。
  - `kernel32.dll`: `GetConsoleTitleA`, `GetLocaleInfoA`, `RaiseException`, `RtlUnwind`, `VirtualQuery`, `GetSystemInfo`, `CompareStringA`, `CompareStringW`, `IsBadWritePtr`, `IsBadReadPtr`, `IsBadCodePtr`, `GetTimeFormatA`, `GetDateFormatA`, `GetEnvironmentVariableA`。
  - `gdi32.dll`: `SetTextColor`, `CreateFontA`, `SetBkMode`, `TextOutA`（`HandleKind::Font` / `SelectObject` 連携含む）。
  - `ole32.dll`: `CoInitialize`, `CoInitializeEx`, `CoUninitialize`, `CoCreateInstance`。
  - `winmm.dll`: `timeGetDevCaps`, `timeSetEvent`, `timeKillEvent`, `midiOutOpen`, `midiOutClose`, `midiOutReset`, `midiOutShortMsg`, `midiOutLongMsg`, `midiOutPrepareHeader`, `midiOutUnprepareHeader`。
- **テスト追加**: `tests/fixtures/d3d8_device_test.c` および `aetherwin_d3d8` スイートを追加（`ctest` 5/5 PASS）。

### Fixed
- 未実装の `IDirect3DDevice8` スロットおよび未実装 Win32 API で 32bit `stdcall` 引数がポップされずスタックズレを起こしていた不具合を解消。

## [v0.2.0] - 2026-12-14

### Added
- **iOS 26/27 TXM Split-W^X JIT 対応**:
  - `IOSJITAllocator`（`ios/AetherWinApp/Utilities/IOSJITAllocator.h` / `.mm`）を実装。StikDebug `universal.js` 互換の ARM64 naked 関数（`JIT26PrepareRegion` / `JIT26Detach`）および呼び出し限定 `SIGTRAP` 安全ガードにより 32 MiB RX 領域を取得し、`vm_remap` + `vm_protect` で同一物理ページの RW ミラーを作成して Split-W^X プールを構成。
  - Unicorn Engine v2.1.1 用 iOS Split-W^X コードキャッシュパッチ（`scripts/patch_unicorn_ios_jit.py`）を追加し、`uc_ios_set_jit_pool`・`uc_tcg_splitwx_diff`・RW 書き込み／RX 実行分離・`sys_dcache_flush` + `sys_icache_invalidate` 同期を両 GitHub Actions ワークフロー（`build-ios.yml` / `release-ios.yml`）に組み込み。
  - `JITDetector` / `LibraryView` に TXM 32MB プール状態表示とワンタップ「StikDebug」起動ボタン（`stikdebug://enable-jit?bundle-id=com.aetherwin.app&pid=<pid>&script-name=universal.js`）を追加し、`ios/project.yml` に `LSApplicationQueriesSchemes: [stikdebug]` を追加。
- **MSVC 6.0 / 7.x CRT（東方Project 原作世代）必須 `kernel32.dll` HLE API 群**:
  - `SetHandleCount`, `GetEnvironmentStringsA`, `GetStringTypeA`, `GetStringTypeExA`, `GetStringTypeExW`, `HeapValidate`, `InterlockedIncrement`, `InterlockedDecrement`, `InterlockedExchange`, `InterlockedCompareExchange`, `GetTimeZoneInformation`（JST UTC+9 設定）を正確な 32bit `stdcall` 引数個数で追加。
- **IAT / HLE 診断ログ強化 & 32bit CRT 初期化テスト**:
  - `PeLoader::Load` / `Emulator::LoadExecutable` で未実装 IAT 一覧 `[LOADER] Unimplemented IAT imports (N): ...` を出力し、`CpuEngine::RecordHleCall` の履歴保持件数を直近 32 件へ拡大、`GetProcAddress` 検索結果と `[UNIMPL]` タグを記録。
  - `/MT` 静的 CRT 初期化および新規 `kernel32` API 群を検証するテストフィクスチャ `tests/fixtures/msvc_crt_init.c` とテストスイート `aetherwin_crt_init` を追加（`ctest` 4/4 PASS）。

### Changed
- `GetVersion`（`0x0A280105`）および `GetVersionExA/W` を Windows XP（5.1 Build 2600）相当へ更新し、`GetFileType`・`GetStringTypeW`・`LCMapStringW`・`SetUnhandledExceptionFilter`・`FlsGetValue` の準拠性を改善。
- `LibraryView.swift` のインポート導線を「ゲームフォルダをインポート」と「単体 `.exe` をインポート」へ分離し、バックグラウンドコピー（`Task.detached`）＋進捗オーバーレイ、`Documents/Games/`・`Documents/` 直下フォルダの自動スキャン、複数 `.exe` 選択・メイン `.exe` 記憶機能を追加。

### Fixed
- iOS 27.0.1（TXM 有効）実機で `uc_emu_start` 直後に発生していた `EXC_BAD_ACCESS / SIGBUS (Instruction Abort Permission fault)` を解消。
- 大容量ゲームフォルダ（445MB 級ファイル含む）のファイルピッカー選択時における UI フリーズ／進行不能問題を解消。
- `kernel32.dll!SetHandleCount` 未実装時に 32bit `stdcall` 引数ポップが不足して `EIP=0x0` へ逸脱する問題を修正。

## [v0.1.0] - 2026-12-13

### Added
- **M1 (CPU / Loader / VFS / Kernel32 / CRT)**:
  - Unicorn Engine v2.1.1 ベースの 32bit (`UC_MODE_32`) / 64bit (`UC_MODE_64`) CPU コアおよび 4KB 境界仮想メモリ管理 (`MemoryManager`) を実装。
  - PE32 / PE32+ ローダー（`.reloc` ベース再配置・IAT トランポリン解決）、32bit GDT/`FS`・64bit `GS_BASE` TEB/PEB 初期化を実装。
  - 組み込み CP932（Shift-JIS）↔ UTF-16/UTF-8 変換テーブルとケースインセンシティブ VFS、`kernel32` / `ucrtbase` HLE を実装。
- **M2 (Win32 GUI / GDI / winmm)**:
  - `user32` ウィンドウ管理・`PeekMessage`/`DispatchMessage` 経由の `WndProc` 再入実行、`gdi32` `CreateDIBSection`/`BitBlt` による BGRA→RGBA 転送、`winmm` タイマー・ジョイスティック API を実装。
- **M3 (Direct3D 8/9 / DirectSound / DirectInput 8 / XInput)**:
  - 32/64bit COM vtable ブリッジ（`com_bridge`）および共通 `D3DDeviceState` を実装。
  - `d3d9` / `d3d8` FFP レンダリングパイプライン、`dsound` ラップアラウンドリングバッファ & ソフトウェアミキサー、`dinput8` / `xinput1_4`（振動フィードバック含む）を実装。
  - Windows 11 ローカルで実 32bit/64bit `.exe` フィクスチャを用いた M1〜M3 自動テストスイート（`ctest` 3/3 PASS）を整備。
- **M4 (iOS App / Metal / AVAudioEngine / GameController / CI・自動リリース)**:
  - 純粋 Objective-C 境界 `AetherWinBridge.h` と `MetalRenderBackend` / `Shaders.metal` / `AVAudioBackend` / `IOSInputBackend` を実装。
  - SwiftUI UI（`LibraryView`, `GameScreenView`, `ControllerMappingView`, `CustomSegmentedControl`）、`JITDetector`、`InputProfileStore` を実装。
  - `macos-15` ランナー上で iOS ARM64 未署名 IPA を生成・自動公開する `build-ios.yml` および `release-ios.yml` を構築。
