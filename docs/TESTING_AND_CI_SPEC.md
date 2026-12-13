# Windows ローカル自動テスト・品質ゲート・トラブルシューティング仕様書 (`docs/TESTING_AND_CI_SPEC.md`)

本ドキュメントは、Antigravity が Windows 11 ローカル環境で全マイルストーンを自律的にビルド・テスト・自己修復するための手順と合格基準を定義する。

## 1. Windows 11 ローカルビルド手順

* **推奨ツールチェーン**: MSYS2 UCRT64（`g++`, `cmake`, `ninja`）。

* **Conda 干渉回避**: ビルドおよび `git clone` 前に、PATH から Conda 環境の優先順位を外すか Git for Windows のフルパスを使用すること。Unicorn の取得に `git clone` が SSL エラーで失敗した場合は、GitHub リリース ZIP をダウンロードしてリポジトリ内の `third_party/`（`%TEMP%` 禁止）へ展開すること。

* **CMake ビルド構成**:

  * `UNICORN_ARCH=x86`, `UNICORN_BUILD_TESTS=OFF`, `BUILD_SHARED_LIBS=OFF`。

  * `AETHERWIN_BUILD_TESTS=ON` で `core` 静的ライブラリと `test_runner.exe` をビルドする。

## 2. テスト用フィクスチャ `.exe` の仕様 (`tests/fixtures/`)

Antigravity は以下の3つの C ソースを **実際の Windows `.exe`** としてコンパイルし、`test_runner.exe` から AetherWin へ読み込ませて自動検証を行う。

### 2.1 `hello_cli.c`（M1: 32bit & 64bit 両対応テスト）

* **ビルド**: 64bit（`x86_64`）および 32bit（`i686` ツールチェーンが無い場合は 32bit PE テストバイナリ生成スクリプトまたは `gcc -m32` で生成）の両方でビルド。

* **検証内容**:

  1. 整数・浮動小数点（SSE2）演算を行い、結果を標準出力（`WriteFile(STD_OUTPUT_HANDLE)` / `printf`）へ出力。

  2. Shift-JIS（CP932）のファイル名（例: `テスト_設定.dat`）でファイル作成・書き込み・読み込みを行い、内容一致を確認。

  3. `VirtualAlloc` / `HeapAlloc` で動的メモリ確保・書き込み・解放を実行。

  4. 終了コード `42` で `ExitProcess(42)`。

* **PASS 条件**: 本物の Windows 上で直接実行した出力と AetherWin 上のコンソールキャプチャが 1 文字も違わず一致し、終了コードが `42` であること。

### 2.2 `gdi_window.c`（M2: Win32 GUI + `WndProc` 再入 + DIB 描画テスト）

* **検証内容**:

  1. `RegisterClassExA` → `CreateWindowExA`（640×480）でウィンドウを生成し、`WM_CREATE` が `WndProc` に届くことを確認。

  2. `CreateDIBSection` で 640×480 ピクセルバッファを作成し、特定座標 `(100, 100)` に赤色 `0x00FF0000`（BGRA）を描画して `BitBlt` で転送。

  3. `PeekMessageA` / `DispatchMessageA` ループで `HeadlessInputBackend` が注入した `WM_KEYDOWN`（`VK_RIGHT`）とマウスクリックを受け取り、描画位置を移動させて2フレーム目を描画後 `PostQuitMessage(0)`。

* **PASS 条件**: `HeadlessRenderBackend` が受け取ったフレームバッファの指定座標の RGBA 値が期待通り（赤色 `R=255, G=0, B=0`）かつ、入力後に描画座標が移動していること。

### 2.3 `mini_danmaku_d3d9.c`（M3: D3D9 + DirectSound + DirectInput/XInput/`joyGetPosEx` 統合テスト）

* **検証内容**:

  1. `Direct3DCreate9` → `CreateDevice`（640×480）→ 32×32 のテクスチャを `CreateTexture` + `LockRect`/`UnlockRect` で生成。

  2. `DirectSoundCreate8` → `CreateSoundBuffer` で 440Hz サイン波 PCM をリングバッファへ書き込み、`Play(DSBPLAY_LOOPING)` を開始。

  3. `DirectInput8Create`（キーボード＆ジョイスティック）、`XInputGetState`、`joyGetPosEx` の各入力を毎フレームポーリング。

  4. 60 フレームのゲームループを実行：

     * フレーム 10〜29 で `HeadlessInputBackend` が「右方向入力＋ショットボタン」を注入 → 自機 X 座標が増加し、弾スプライトが加算合成（`SRCALPHA / ONE`）で `DrawPrimitiveUP` される。

     * フレーム 30 で被弾イベントを模擬し、`XInputSetState(0, 32768, 16384)` を呼び出して振動をトリガ。

* **PASS 条件**:

  * `HeadlessRenderBackend` が 60 回 `EndFrameAndPresent` を受け取り、累計 `DrawPrimitiveUP` 呼び出し回数が期待値以上であること。

  * 加算合成（`Additive`）と通常アルファブレンド（`AlphaBlend`）の双方がコマンド記録されていること。

  * 自機座標が入力前後で期待量だけ移動していること。

  * `HeadlessAudioBackend` が非ゼロの PCM ミキシング出力を1回以上受け取っていること。

  * `HeadlessInputBackend` が `SetVibration(0, ~0.5f, ~0.25f)` コールバックを受信していること。

## 3. マイルストーン別 完了ゲート

| Milestone | 必須コマンド / 確認項目 | 合格条件 | 
| ----- | ----- | ----- | 
| **M1** | `test_runner.exe --suite m1` | 32bit/64bit CLI 出力完全一致、CP932 ファイル I/O 成功、終了コード `42` | 
| **M2** | `test_runner.exe --suite m2` | `WndProc` 再入成功、DIB ピクセル値検証 PASS、入力イベント反映 PASS | 
| **M3** | `test_runner.exe --suite m3` | D3D9 描画コマンド・ブレンド・DirectSound PCM・DirectInput/XInput/`joyGetPosEx`・振動すべて PASS | 
| **M4** | `test_runner.exe --suite all` + iOS 構文・YAML 静的検証 | M1〜M3 全件 PASS、`ios/project.yml` と `.github/workflows/build-ios.yml` の YAML 妥当性 OK、Bridging Header に C++ 汚染なし | 

## 4. よくある失敗パターンと自己修復チェックリスト

| 症状 / エラー | 典型的な原因 | 確実な修正手順 | 
| ----- | ----- | ----- | 
| `uc_mem_map` が `UC_ERR_ARG` を返す | アドレスまたはサイズが `0x1000` 倍数でない、または既存マップと重複 | `MemoryManager` で必ず 4KB アラインし、既存区間チェックを行う | 
| 起動直後に `UC_ERR_READ_UNMAPPED` (`0x0` または `0x30` 付近) | `FS`（32bit）または `GS_BASE`（64bit）の TEB/PEB が未設定 | `CPU_LOADER_SPEC.md` §4 に従い GDT / `GS_BASE` と TEB 必須フィールドを初期化 | 
| HLE 関数から戻った直後に `UC_ERR_FETCH_UNMAPPED` | 32bit の `stdcall` と `cdecl` の `ESP` 調整ミス、または 64bit でシャドウスペースを誤ってポップ | 呼び出し規約ごとの `ESP/RSP` 加算量を見直し、戻り先アドレスをログ出力して確認 | 
| `WndProc` 呼び出し後にレジスタが破壊される | コールバック再入時に Unicorn のコンテキスト退避／復元が漏れている | `CallGuestFunction` の前後で全汎用レジスタとフラグを退避・復元する | 
| D3D 描画の色が赤と青で逆になる | `D3DCOLOR`（BGRA）を RGBA としてそのまま渡している | `R = (c >> 16) & 0xFF`, `B = c & 0xFF` の順序で変換する | 
| 日本語ファイルが見つからない | UTF-8 として開いている、または大文字小文字が一致していない | `VFS` で CP932 → UTF-8 変換とケースインセンシティブ探索を通す | 
| iOS ビルドで Swift が C++ ヘッダエラーを出す | `AetherWinBridge.h` に C++ ヘッダをインクルードしている | C++ 依存をすべて `.mm` 側へ隠し、`.h` は純粋 ObjC 宣言のみにする | 
