# GEMINI.md — AetherWin (iOS Win32/Win64 .exe Emulator) Master Autonomous Rules

このリポジトリは、iOS（非脱獄・JIT有効環境）上で **32bit Win32（東方Project 原作ターゲット）および 64bit Win64（x86_64）の `.exe`** を OS ブートなしで直接高速実行するエミュレータ **AetherWin** のプロジェクトである。

## 1. 自律実行ポリシー（厳守）

- **途中確認なしで完走すること**: 設計・実装・ビルド・Windows ローカル自動テスト・バグ修正・iOS 実装・GitHub Actions 構築・README/リリース整備まで、ユーザーへの中間確認で止まらず最後まで自律的にやり切る。
- **仕様書の分割参照ルール**: 実装に入る前に必ず `docs/SPEC.md` を読み、各フェーズの実装直前に対応する専門仕様書を全文読み込むこと（記憶や推測で実装しない）。
- **README・自動リリース仕様書の必須読み込みと同期**: 機能追加・バグ修正・ビルド/CI 設定変更・リリース作業を行う際は、必ず **`docs/README_SPEC.md`** および **`docs/RELEASE_SPEC.md`** を読み込み、変更内容に合わせて `README.md`、`CHANGELOG.md`、`.github/workflows/release-ios.yml` を仕様通りに最新状態へ同期すること。
- **ビルド➡自動リリース完走ルール（ユーザー指示に基づく恒久ルール）**: 機能追加・バグ修正・ビルド/CI 設定変更を行った際は、Windows ローカルビルドおよび全自動テスト合格を確認した直後に、`CHANGELOG.md` の次期 SemVer 見出し（`## [vX.Y.Z] - YYYY-MM-DD`）・`README.md`・`ios/project.yml`（`CFBundleShortVersionString` / `CFBundleVersion`）を最新化し、コミット → `main` push → SemVer タグ作成・push → GitHub Actions（`release-ios.yml`）の iOS ARM64 IPA ビルド＆GitHub Release 公開完了確認 → `dist/` への成果物取得までをユーザー確認なしで自動完走すること。
- **手抜き・プレースホルダ禁止**: `// TODO`、空関数、ダミー値返却によるテスト通過偽装を厳禁とする。すべての受け入れテストが実際の `.exe` 実行で PASS するまで実装・修正を繰り返すこと。
- ユーザーへの報告は日本語で行うこと。

## 2. ドキュメント参照マップ（フェーズ別）

| 実装フェーズ | 必ず事前に読むべき仕様書 | 主な成果物 |
| :--- | :--- | :--- |
| **全体設計・構成確認** | `docs/SPEC.md`, `README.md` | リポジトリ骨格、CMake 構成、インターフェース定義 |
| **M1: CPU + PEローダー + CLI** | `docs/CPU_LOADER_SPEC.md`, `docs/WIN32_HLE_SPEC.md`, `docs/TESTING_AND_CI_SPEC.md` | `cpu_engine`, `pe_loader`, `memory_manager`, `vfs`, `kernel32`, `crt`, `hello_cli` テスト |
| **M2: Win32 GUI + GDI** | `docs/WIN32_HLE_SPEC.md`, `docs/TESTING_AND_CI_SPEC.md` | `user32`（`WndProc` 再入含む）, `gdi32`, `winmm`, `HeadlessRenderBackend`, `gdi_window` テスト |
| **M3: D3D8/9 + Audio + Full Input** | `docs/GRAPHICS_AUDIO_INPUT_SPEC.md`, `docs/WIN32_HLE_SPEC.md`, `docs/TESTING_AND_CI_SPEC.md` | `com_bridge`, `d3d_common`, `d3d9`, `d3d8`, `dsound`, `dinput8`, `xinput`, `mini_danmaku_d3d9` テスト |
| **M4: iOS App + Metal + CI** | `docs/IOS_UI_BUILD_SPEC.md`, `docs/GRAPHICS_AUDIO_INPUT_SPEC.md`, `docs/RELEASE_SPEC.md` | `MetalRenderBackend`, `Shaders.metal`, `AVAudioBackend`, `IOSInputBackend`, SwiftUI UI, `project.yml`, `build-ios.yml` |
| **README・自動リリース基盤（変更時は毎回参照）** | `docs/README_SPEC.md`, `docs/RELEASE_SPEC.md` | `README.md`, `CHANGELOG.md`, `.github/workflows/release-ios.yml`, SemVer タグ自動リリース |

## 3. 失敗を防ぐための絶対制約

1. **CPU コアは Unicorn Engine v2 のみ使用**: x86/x86_64 デコーダや ARM64 機械語エンコーダを自前実装しない。`UC_MODE_32` と `UC_MODE_64` の両対応を維持すること。
2. **厳密なプラットフォーム分離**: `core/` 内に Objective-C / Metal / UIKit / AVFoundation / Win32 生API（`<windows.h>`）への依存を持ち込まない。ホスト描画・音声・入力はすべて `backends.hpp` の抽象インターフェース経由とする。
3. **4KB ページアラインメント厳守**: Unicorn の `uc_mem_map` はアドレス・サイズともに必ず `0x1000`（4096 バイト）境界にアラインすること。端数渡しによる `UC_ERR_ARG` クラッシュを禁止する。
4. **Shift-JIS（CP932）とケースインセンシティブ VFS**: 日本語ファイルパスやウィンドウタイトルを壊さないため、`A` 系 API は必ず CP932 ↔ UTF-8 変換を通し、仮想ファイルシステムは大文字小文字を区別しないパス解決を行うこと。
5. **Windows 環境でのツール干渉回避**:
   - `git clone` 時は Conda `(base)` の OpenSSL 干渉を避け、Git for Windows の `git` を使用すること。失敗時は ZIP ダウンロード＋作業ディレクトリ直下（`%TEMP%` 禁止）へ展開するフォールバックを使う。
   - Unicorn のビルドは `UNICORN_ARCH=x86` のみ有効化してビルド時間とリンクエラー要因を最小化する。
6. **iOS 27 SwiftUI 互換**: 標準の `.pickerStyle(.segmented)` はシート／タブ内で無反応になる不具合があるため使用禁止。必ず `CustomSegmentedControl.swift`（`Button` + `.contentShape(Rectangle())`）を使うこと。
7. **GitHub Actions ランナー & ワークフロー整合性（`docs/RELEASE_SPEC.md` 準拠）**:
   - `.github/workflows/build-ios.yml` および `.github/workflows/release-ios.yml` は `macos-15`（または `macos-26-intel`）を明示指定し、`macos-latest` を使わないこと。
   - `build-ios.yml` のビルド手順・CMake フラグ・Unicorn パッチを変更した場合は、必ず `docs/RELEASE_SPEC.md` §2 に従い `release-ios.yml` にも同一の変更を反映して整合性を維持すること。
8. **README・CHANGELOG 事実厳守（`docs/README_SPEC.md` 準拠）**:
   - `README.md` の更新時は `docs/README_SPEC.md` の必須 10 セクション構成を遵守し、未実装機能や未検証結果を「実装済み」として記載しないこと。
   - `CHANGELOG.md` は Keep a Changelog 準拠（`## [vX.Y.Z] - YYYY-MM-DD` 見出し）を維持し、`release-ios.yml` の自動リリースノート抽出が壊れない形式にすること。

## 4. 自己修復プロトコル（エラー発生時）

ビルドエラーまたはテスト失敗が発生した場合、推測で場当たり修正せず以下の手順を必ず踏むこと：

1. **エラー分類**: コンパイルエラー / リンクエラー / Unicorn 実行時エラー（`UC_ERR_READ_UNMAPPED`, `UC_ERR_FETCH_UNMAPPED`, `UC_ERR_INSN_INVALID`）/ HLE 結果不一致 のいずれかを特定する。
2. **トレースダンプ**: Unicorn 例外時は直前の `EIP/RIP`, `ESP/RSP`, スタックトップ 8 ワード、直近の HLE API 呼び出し履歴をログ出力させて原因を確定する。
3. **仕様照合**: `docs/TESTING_AND_CI_SPEC.md` のトラブルシューティング表および該当 `docs/*_SPEC.md` と照合して根本原因を修正する。
4. **回帰テスト**: 修正後は直前のテストだけでなく、M1 からの全テストスイートを再実行してリグレッションがないことを確認する。

## 5. 最終完了ゲート（Definition of Done）

以下すべてを満たした時点で完了報告を行うこと：

1. Windows ローカルで `core/` および全テストスイートが警告最小・エラーゼロでビルドできる。
2. M1（32bit & 64bit CLI）、M2（Win32 GUI + GDI）、M3（D3D9/D3D8 + DirectSound + DirectInput/XInput/`joyGetPosEx`）の全自動テストが PASS する。
3. `ios/` 配下の SwiftUI / ObjC++ / Metal コード、`ios/project.yml`、`.github/workflows/build-ios.yml` が `docs/IOS_UI_BUILD_SPEC.md` の仕様を過不足なく満たしている。
4. `README.md` と `CHANGELOG.md` が `docs/README_SPEC.md` に準拠し、最新の実装およびテスト結果と完全に一致している。
5. `.github/workflows/release-ios.yml` が `docs/RELEASE_SPEC.md` に準拠し、`build-ios.yml` と同一のビルド構成・`permissions: contents: write`・`AetherWin-${VERSION}-unsigned.ipa` / `SHA256SUMS.txt` 生成・冪等リリース公開を満たしている。
6. 変更コミットの `main` push、SemVer タグ作成・push、`release-ios.yml` の iOS ARM64 IPA ビルド＆GitHub Release 公開成功、および `dist/` へのリリース成果物取得・SHA-256 検証が完了している。
