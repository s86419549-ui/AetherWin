# Changelog

All notable changes to this project will be documented in this file.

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
