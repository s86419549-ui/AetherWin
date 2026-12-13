# README 仕様書 (`docs/README_SPEC.md`)

本ドキュメントは、リポジトリの顔となる `README.md` および変更履歴 `CHANGELOG.md` の構成・記載ルール・品質基準を定義する。

## 1. 基本方針（事実厳守・虚偽記載禁止）

- **主言語**: 日本語をメインとし、技術用語・API 名・コマンド・パス等は原語（英語）のまま正確に記述する。
- **実装との厳密一致**: 実装されていない機能（例: Direct3D 11/12、Vulkan、ネットワーク通信、`winhttp` 等）や未実行のテスト結果を「実装済み」「動作確認済み」として記載しないこと。
- **テスト結果の正確性**: M1〜M4 の現状（M1: 32bit/64bit CLI + CP932 VFS、M2: Win32 GUI `WndProc` 再入 + GDI DIB、M3: D3D9/D3D8 + DirectSound + DirectInput8/XInput/`winmm`、M4: iOS SwiftUI + Metal + AVAudioEngine + GameController + GitHub Actions CI）のみを根拠に基づいて記載すること。

## 2. `README.md` 必須セクション構成

以下の順序・見出し構成をすべて満たすこと。

1. **タイトル & バッジ**:
   - プロジェクト名 `AetherWin` とキャッチコピー。
   - GitHub Actions ワークフロー（`Build iOS Unsigned IPA` / `Release iOS IPA`）・対象プラットフォーム（`iOS 17.0+ ARM64`）・コア技術（`C++20` / `Unicorn Engine v2` / `Metal`）のバッジ。
2. **概要**:
   - 非脱獄・JIT 有効化済みの iOS デバイス上で Windows 実行ファイル（`.exe`）を OS ブートなしで直接実行するユーザー空間エミュレータであることの説明。
3. **主な特徴**:
   - PE32 (32bit x86) / PE32+ (64bit x86_64) 両対応、Direct Win32/Win64 HLE、Shift-JIS（CP932）組み込み変換テーブル＆ケースインセンシティブ VFS、60fps Metal 描画・AVAudioEngine 音声・4 系統入力対応（DirectInput8 / XInput / `winmm` / `user32`）。
4. **対応アーキテクチャ（PE32 / PE32+）**:
   - 32bit Win32（x86 / `0x010B`）と 64bit Win64（x86_64 / `0x020B`）の仮想メモリマップ概要・呼び出し規約（`stdcall` / `cdecl` / `thiscall` / Win64 ABI）・TEB/PEB 初期化方針の表。
5. **アーキテクチャ構成表**:
   - `docs/SPEC.md` §3 準拠の 5 層構成（iOS UI / iOS ネイティブバックエンド / Win32・Win64 HLE / ローダー＆実行コア / Unicorn v2）および一方向依存ルール。
6. **サブシステム対応表（Graphics / Audio / Input）**:
   - **Direct3D 8/9 → Metal**: FFP（`vs_2d_rhw`, `vs_3d_mvp`, `fs_textured`, `fs_untextured`）、4 ブレンドモード（`Opaque` / `AlphaBlend` / `Additive` / `Multiply`）、テクスチャ形式変換。
   - **DirectSound → `AVAudioEngine`**: リングバッファ `Lock`/`Unlock` ラップアラウンド、ソフトウェアリサンプリング＆ミリベル音量ミキサー、`AVAudioSourceNode` 出力。
   - **DirectInput8 / XInput / `winmm` / `user32` → iOS デバイス**: `GCController`（最大 4 台）+ `CoreHaptics`、`GCKeyboard`、`GCMouse`、タッチ操作 3 モード（STG 相対ドラッグ / 仮想パッド / 仮想トラックパッド）。
7. **iOS サイドロード & JIT 有効化手順**:
   - GitHub Releases または GitHub Actions Artifacts から `AetherWin-<version>-unsigned.ipa` を取得する手順。
   - AltStore / SideStore / Sideloadly 等での署名・サイドロード手順。
   - StikDebug / SideJIT 等で `CS_DEBUGGED` JIT を有効化する手順（アプリ上部の `JIT Active` / `JIT Required` バナーによる判定）。
8. **ローカルビルド & 自動テスト手順（Windows 11）**:
   - Visual Studio 2026 / MSVC (`vcvarsall.bat`) + CMake + Ninja（`-DCMAKE_POLICY_VERSION_MINIMUM=3.5`）でのビルド手順。
   - `tests/build_fixtures.ps1` による実 `.exe` フィクスチャビルド、`test_runner.exe --suite all` および `ctest --test-dir build --output-on-failure` の実行手順と各スイート（M1〜M3）の検証内容。
9. **ディレクトリ構成**:
   - `core/`, `tests/`, `ios/`, `docs/`, `.github/workflows/` のツリー。
10. **免責事項 / ライセンス**:
    - ユーザー自身が正当に所有する `.exe` / ゲームデータのみを使用すること、対象アプリの著作権・利用規約遵守に関する免責事項、およびサードパーティ依存（Unicorn Engine v2）への言及。

## 3. `CHANGELOG.md` 仕様

- Keep a Changelog 準拠（`## [v0.1.0] - YYYY-MM-DD` 見出し）。
- `docs/RELEASE_SPEC.md` のリリースノート自動抽出スクリプトが `## [vX.Y.Z]` または `## vX.Y.Z` 見出しをキーにセクションを抽出できる形式で記述すること。
