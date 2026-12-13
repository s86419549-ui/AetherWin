# iOS アプリ・ObjC++ ブリッジ・ビルドパイプライン仕様書 (`docs/IOS_UI_BUILD_SPEC.md`)

本ドキュメントは、iOS 実機向け SwiftUI UI、ObjC++ ブリッジ境界、JIT 検出、XcodeGen (`project.yml`)、および GitHub Actions (`.github/workflows/build-ios.yml`) の完全仕様を定義する。

## 1. Swift ↔ Objective-C++ ↔ C++20 ブリッジ境界設計（ビルド失敗防止）

Swift は C++20 の複雑なテンプレートや Unicorn ヘッダを直接インポートするとコンパイルエラーを起こしやすい。以下の **純粋 Objective-C ヘッダ境界** を厳守すること。

- **`ios/AetherWinApp/Bridge/AetherWinBridge.h`**（Swift Bridging Header に含める）:
  - `#include` するのは `<Foundation/Foundation.h>` と `<MetalKit/MetalKit.h>` のみ。C++ ヘッダを一切インクルードしない。
  - 公開クラス `@interface AetherWinRunner : NSObject`:
    - `- (BOOL)loadExecutableAtPath:(NSString *)exePath error:(NSError **)error;`
    - `- (void)attachMetalView:(MTKView *)mtkView;`
    - `- (void)start;` / `- (void)pause;` / `- (void)stop;`
    - `- (void)applyInputProfileJSON:(NSString *)jsonString;`
    - `- (void)sendVirtualKey:(uint8_t)dikCode pressed:(BOOL)pressed;`
    - `- (void)sendTouchDeltaX:(float)dx deltaY:(float)dy;`
    - `@property (nonatomic, readonly) double currentFPS;`
    - `@property (nonatomic, readonly) NSString *architectureName;` (`"x86 (32-bit)"` / `"x86_64 (64-bit)"`)
    - `@property (nonatomic, copy, nullable) void (^onLogMessage)(NSString *line);`
- **`ios/AetherWinApp/Bridge/AetherWinBridge.mm`**:
  - C++20 の `aetherwin::Emulator`、`MetalRenderBackend`、`AVAudioBackend`、`IOSInputBackend` を内部メンバとして保持し、専用エミュレーションスレッド上で 60fps ループを回す。

## 2. JIT 有効化状態の検出 (`JITDetector.swift`)

非脱獄 iOS では外部デバッガ（StikDebug / SideJIT 等）による `CS_DEBUGGED` フラグが立っているかを起動時にチェックして UI へ表示する。

- Darwin 非公開宣言を C/ObjC ヘルパ経由で呼び出す：
  - `extern int csops(pid_t pid, unsigned int ops, void *useraddr, size_t usersize);`
  - `CS_OPS_STATUS = 0`, `CS_DEBUGGED = 0x10000000`。
  - `(flags & CS_DEBUGGED) != 0` なら `isJITEnabled = true`。
- 未有効時はクラッシュさせず、画面上部に「JIT 未有効（デバッガ未接続）」バナーと手順ガイドを表示する。

## 3. SwiftUI UI 画面仕様

### 3.1 `LibraryView.swift`
- `UIDocumentPickerViewController`（または SwiftUI `.fileImporter`）で `.exe` 単体およびフォルダ一式を `Documents/Games/<Name>/` へインポート。
- 各ゲームカードにタイトル、アーキテクチャバッジ（PE32 / PE32+）、最終プレイ日時、設定ボタン（`ControllerMappingView` へ遷移）を表示。
- 上部ステータスバーに JIT 状態（緑: `JIT Active` / オレンジ: `JIT Required`）と接続中コントローラアイコンを表示。

### 3.2 `GameScreenView.swift`
- `MTKView` を `UIViewRepresentable` でラップし、アスペクト比維持（4:3 / 16:9 / 整数スケーリング切替）で描画。
- **縦持ちレイアウト**: 上部にゲーム画面、下部に STG 相対ドラッグパッドまたは仮想ゲームパッドを配置し、画面に指が被らない構成。
- **横持ちレイアウト**: 全画面表示＋透過率調整可能なオーバーレイボタン。
- 物理コントローラ接続時かつ `autoHideVirtualPad == true` の場合は仮想パッドを自動的に非表示にする。
- 右上コンパクト HUD: FPS 表示、コントローラ設定ボタン、ポーズ／終了メニュー、デバッグログドロワー切替。

### 3.3 `ControllerMappingView.swift` & `CustomSegmentedControl.swift`
- **接続デバイス表示**: 接続中の `GCController` 名・バッテリー残量、`GCKeyboard`、`GCMouse` の状態とリアルタイム入力テストバー。
- **プリセット & カスタム設定**: 東方/STG・標準ゲームパッド・マウス＆キーボード切替、ボタンリマップ、デッドゾーン（スライダー）、連射（ターボ）設定、振動 ON/OFF、仮想パッド透過度・サイズ調整。
- **iOS 27 必須対応**: セグメント切替には標準 `.pickerStyle(.segmented)` を**絶対に使わず**、`CustomSegmentedControl.swift`（`HStack` + `Button` + `.contentShape(Rectangle())` + アニメーション付き背景カプセル）を使用すること。

## 4. XcodeGen プロジェクト定義 (`ios/project.yml`)

```yaml
name: AetherWin
options:
  bundleIdPrefix: com.aetherwin
  deploymentTarget:
    iOS: "17.0"
  xcodeVersion: "16.0"

targets:
  AetherWin:
    type: application
    platform: iOS
    sources:
      - path: AetherWinApp
    settings:
      base:
        PRODUCT_BUNDLE_IDENTIFIER: com.aetherwin.app
        SWIFT_VERSION: "5.10"
        CLANG_CXX_LANGUAGE_STANDARD: "gnu++20"
        SWIFT_OBJC_BRIDGING_HEADER: "AetherWinApp/Bridge/AetherWinBridge.h"
        HEADER_SEARCH_PATHS:
          - "$(SRCROOT)/../core/include"
          - "$(SRCROOT)/build_deps/unicorn/include"
        LIBRARY_SEARCH_PATHS:
          - "$(SRCROOT)/build_deps/lib"
        OTHER_LDFLAGS:
          - "-laetherwin_core"
          - "-lunicorn"
          - "-lc++"
        ENABLE_BITCODE: NO
        CODE_SIGNING_ALLOWED: NO
        INFOPLIST_KEY_UIFileSharingEnabled: YES
        INFOPLIST_KEY_LSSupportsOpeningDocumentsInPlace: YES
        INFOPLIST_KEY_GCSupportsControllerUserInteraction: YES
    dependencies:
      - sdk: Metal.framework
      - sdk: MetalKit.framework
      - sdk: AVFoundation.framework
      - sdk: GameController.framework
      - sdk: CoreHaptics.framework
```

## 5. GitHub Actions ビルドワークフロー (`.github/workflows/build-ios.yml`)

- **ランナー**: `runs-on: macos-15`（必要に応じて `macos-26-intel` へ切替可能。`macos-latest` は使用禁止）。
- **ビルド手順（失敗防止チェックポイント付き）**:
  1. **ツール準備**: `brew install cmake ninja xcodegen`（未導入の場合）。
  2. **Unicorn Engine v2 iOS ARM64 静的ビルド**:
     - `git clone --depth 1 --branch 2.1.1 https://github.com/unicorn-engine/unicorn.git`（失敗時は公式リリース tarball ZIP へフォールバック）。
     - CMake クロスコンパイル設定：
       - `-DCMAKE_SYSTEM_NAME=iOS`
       - `-DCMAKE_OSX_ARCHITECTURES=arm64`
       - `-DCMAKE_OSX_DEPLOYMENT_TARGET=17.0`
       - `-DUNICORN_ARCH=x86`
       - `-DUNICORN_BUILD_TESTS=OFF`
       - `-DBUILD_SHARED_LIBS=OFF`
       - `-DCMAKE_BUILD_TYPE=Release`
     - 生成された `libunicorn.a` とヘッダを `ios/build_deps/lib/` および `ios/build_deps/unicorn/include/` へコピー。
  3. **`core/` iOS ARM64 静的ビルド**:
     - 同一 iOS クロスコンパイルフラグで `core/` をビルドし、`libaetherwin_core.a` を `ios/build_deps/lib/` へコピー。
  4. **XcodeGen & `xcodebuild`**:
     - `cd ios && xcodegen generate`
     - `xcodebuild -project AetherWin.xcodeproj -scheme AetherWin -sdk iphoneos -configuration Release -derivedDataPath build CODE_SIGNING_ALLOWED=NO CODE_SIGNING_REQUIRED=NO`
  5. **未署名 `.ipa` パッケージング**:
     - `mkdir -p dist/Payload && cp -R build/Build/Products/Release-iphoneos/AetherWin.app dist/Payload/`
     - `cd dist && zip -r AetherWin-unsigned.ipa Payload`
     - `actions/upload-artifact@v4` で `AetherWin-unsigned.ipa` をアップロード。
