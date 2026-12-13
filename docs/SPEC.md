# AetherWin — 全体アーキテクチャ仕様書 (`docs/SPEC.md`)

## 1. プロジェクト概要

**AetherWin** は、非脱獄・JIT有効化済みの iOS デバイス上で Windows 実行ファイル（`.exe`）を OS ブートなしで直接高速実行するユーザー空間エミュレータである。

- **主ターゲット**:
  - **32bit Win32（x86 / PE32）**: 東方Project 原作（紅魔郷〜最新作クラス：Direct3D 8/9 固定機能パイプライン + DirectSound + DirectInput 8 / `winmm` ジョイスティック）を **60fps** で動作させる。
  - **64bit Win64（x86_64 / PE32+）**: 64bit CLI ツール、2D インディーゲーム（XInput / DirectInput 対応）、軽量 GUI アプリ。
- **方式**: **直接 Win32/Win64 HLE + Unicorn Engine v2（x86/x86_64 → ARM64 JIT）+ Metal / AVAudioEngine / GameController**。
- **品質・完走戦略**: コアエンジンを C++20 で完全プラットフォーム独立に実装し、Windows 11 ローカルで本物の 32bit/64bit `.exe` を使った自動テスト（Headless バックエンド）を全 PASS させたうえで、GitHub Actions（macOS + XcodeGen）により iOS ARM64 IPA を自動生成する。

## 2. 分割仕様書インデックス

詳細仕様は責務ごとに以下の5ドキュメントへ分割されている。各モジュール実装時は必ず該当ドキュメントを正本として参照すること。

| ドキュメント | 対象領域 | 主な記載内容 |
| :--- | :--- | :--- |
| `docs/CPU_LOADER_SPEC.md` | CPU / ローダー / メモリ / ABI | Unicorn 32/64bit 制御、4KB ページメモリマップ、PE32/PE32+ パース、`.reloc`、IAT トランポリン、TEB/PEB、呼び出し規約、`WndProc` 再入実行 |
| `docs/WIN32_HLE_SPEC.md` | OS API / VFS / COM | `kernel32` / `user32` / `winmm` / `gdi32` / `ucrtbase` 必須関数一覧、CP932↔UTF-8 VFS、HANDLE 管理、32/64bit COM vtable レイアウト |
| `docs/GRAPHICS_AUDIO_INPUT_SPEC.md` | 描画 / 音声 / 入力 | D3D8 & D3D9 FFP → Metal パイプライン、DirectSound → `AVAudioEngine` ミキサー、DirectInput8 / XInput / `winmm` → `GCController` / `GCKeyboard` / `GCMouse` / `CoreHaptics` / タッチ操作、プロファイル JSON |
| `docs/IOS_UI_BUILD_SPEC.md` | iOS アプリ / CI/CD | SwiftUI 画面設計、ObjC++ ブリッジ境界、iOS 27 カスタムUI、Unicorn ARM64 クロスビルド、`project.yml`、`build-ios.yml` |
| `docs/TESTING_AND_CI_SPEC.md` | テスト / 品質ゲート | Windows 11 ローカルビルド手順、32/64bit フィクスチャ `.exe`、Headless 検証アサーション、M1〜M4 完了基準、失敗時トラブルシューティング |
| `docs/README_SPEC.md` | ドキュメント / README | `README.md`・`CHANGELOG.md` の必須構成、事実厳守ルール、対応表・導入手順の記載基準 |
| `docs/RELEASE_SPEC.md` | 自動リリース CI/CD | SemVer タグ・手動トリガによる `release-ios.yml`、IPA + `SHA256SUMS.txt` 生成、GitHub Release 冪等公開 |

## 3. レイヤー構成と依存方向

依存関係は厳密に一方向（上位層 → 下位層）とし、循環依存とプラットフォーム汚染を防ぐ。

| レイヤー | 実装言語 | 依存先 | 役割 |
| :--- | :--- | :--- | :--- |
| **iOS UI / App 層** | Swift (SwiftUI) | ObjC++ Bridge | ライブラリ管理、ゲーム画面、コントローラ設定 UI、JIT 検出 |
| **iOS ネイティブバックエンド層** | Objective-C++ / Metal | `core/include` の抽象インターフェース | `MetalRenderBackend`, `AVAudioBackend`, `IOSInputBackend` |
| **Win32/Win64 HLE 層** | C++20 | CPU / Memory / VFS / Backends | 各 DLL の API 実装、COM オブジェクト管理 |
| **ローダー & 実行コア層** | C++20 | Unicorn Engine v2 | PE32/PE32+ ローダー、仮想メモリ、IAT フック、ABI ディスパッチ |
| **CPU エミュレーション層** | C (Unicorn v2) | なし | x86 / x86_64 命令デコードおよび ARM64/x64 JIT 実行 |

## 4. リポジトリディレクトリ構成

```text
AetherWin/
├── GEMINI.md
├── docs/
│   ├── SPEC.md
│   ├── CPU_LOADER_SPEC.md
│   ├── WIN32_HLE_SPEC.md
│   ├── GRAPHICS_AUDIO_INPUT_SPEC.md
│   ├── IOS_UI_BUILD_SPEC.md
│   └── TESTING_AND_CI_SPEC.md
├── third_party/                    # Unicorn Engine v2 (FetchContent または vendor)
├── core/
│   ├── CMakeLists.txt
│   ├── include/aetherwin/
│   │   ├── types.hpp               # 共通型・アーキテクチャ enum・ログ構造体
│   │   ├── emulator.hpp            # Emulator クラス（Load / RunFrame / Stop）
│   │   ├── cpu_engine.hpp          # Unicorn 32/64bit ラッパー
│   │   ├── memory_manager.hpp      # 4KB アライン仮想メモリ・ヒープ管理
│   │   ├── pe_loader.hpp           # PE32 / PE32+ ローダー & IAT トランポリン
│   │   ├── vfs.hpp                 # CP932 対応・大文字小文字無視 VFS
│   │   ├── backends.hpp            # IRenderBackend / IAudioBackend / IInputBackend
│   │   ├── headless_backends.hpp   # Windows 自動テスト用 Headless 実装
│   │   └── hle/
│   │       ├── dispatcher.hpp      # 32bit/64bit 呼び出し規約ディスパッチャ
│   │       ├── handle_table.hpp    # 統一 HANDLE 管理
│   │       ├── com_bridge.hpp      # 32/64bit COM vtable 生成器
│   │       ├── kernel32.hpp
│   │       ├── user32.hpp
│   │       ├── winmm.hpp
│   │       ├── gdi32.hpp
│   │       ├── d3d_common.hpp
│   │       ├── d3d9.hpp
│   │       ├── d3d8.hpp
│   │       ├── dsound.hpp
│   │       ├── dinput8.hpp
│   │       ├── xinput.hpp
│   │       └── crt.hpp
│   └── src/                        # ヘッダと 1:1 対応する実装ファイル
├── tests/
│   ├── CMakeLists.txt
│   ├── fixtures/
│   │   ├── hello_cli.c             # M1: CLI・ファイルI/O・CP932 テスト
│   │   ├── gdi_window.c            # M2: Win32 WndProc・DIB 描画・入力テスト
│   │   └── mini_danmaku_d3d9.c     # M3: D3D9 スプライト・DirectSound・DInput/XInput/winmm テスト
│   └── test_runner.cpp             # M1〜M3 自動検証スイート
├── ios/
│   ├── project.yml                 # XcodeGen 定義
│   └── AetherWinApp/
│       ├── AetherWinApp.swift
│       ├── Bridge/
│       │   ├── AetherWinBridge.h
│       │   └── AetherWinBridge.mm
│       ├── Backends/
│       │   ├── MetalRenderBackend.mm
│       │   ├── Shaders.metal
│       │   ├── AVAudioBackend.mm
│       │   └── IOSInputBackend.mm
│       ├── Utilities/
│       │   ├── JITDetector.swift
│       │   └── InputProfileStore.swift
│       └── Views/
│           ├── LibraryView.swift
│           ├── GameScreenView.swift
│           ├── ControllerMappingView.swift
│           └── CustomSegmentedControl.swift
└── .github/
    └── workflows/
        └── build-ios.yml
```
