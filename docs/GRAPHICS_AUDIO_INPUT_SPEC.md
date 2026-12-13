# グラフィックス・オーディオ・入力統合仕様書 (`docs/GRAPHICS_AUDIO_INPUT_SPEC.md`)

本ドキュメントは、Direct3D 8/9 → Metal 描画、DirectSound → `AVAudioEngine` 音声、および DirectInput 8 / XInput / `winmm` → iOS 入力デバイス（コントローラ・キーボード・マウス・タッチ・振動）の完全仕様を定義する。

## 1. 抽象バックエンドインターフェース (`core/include/aetherwin/backends.hpp`)

`core/` は以下の3つの純粋仮想インターフェースのみに依存する。Windows テスト時は `Headless*Backend`、iOS 実機時は `MetalRenderBackend` / `AVAudioBackend` / `IOSInputBackend` を注入する。

- **`IRenderBackend`**:
  - `Init(uint32_t width, uint32_t height)`
  - `PresentFramebuffer(const uint8_t* rgba, uint32_t width, uint32_t height)`（GDI DIB 描画用）
  - `CreateTexture(uint32_t width, uint32_t height)` → `TextureHandle`
  - `UpdateTexture(TextureHandle, const uint8_t* rgba, uint32_t width, uint32_t height)`
  - `DestroyTexture(TextureHandle)`
  - `BeginFrame(uint32_t clear_flags, uint32_t clear_argb, float clear_z)`
  - `SubmitDrawCommand(const D3DDrawCommand& cmd)`（頂点配列・インデックス配列・FVF・ブレンド状態・テクスチャ・MVP行列・フォグ情報）
  - `EndFrameAndPresent()`
- **`IAudioBackend`**:
  - `Init(uint32_t sample_rate, uint16_t channels)`（標準 44100Hz / 2ch）
  - `SubmitMixedPCM(const int16_t* samples, size_t frame_count)` またはプル型ミキサーコールバック登録 `SetMixerCallback(fn)`
  - `Shutdown()`
- **`IInputBackend`**:
  - `Poll()`
  - `GetKeyboardState(uint8_t dik_keys[256])`
  - `GetMouseState(MouseState& out)`（相対 `dx, dy, wheel`・絶対 `x, y`・ボタンビットマスク）
  - `GetGamepadCount()` / `GetGamepadState(uint32_t index, GamepadState& out)`（左/右スティック `-1.0..1.0`、L2/R2トリガ `0.0..1.0`、D-Pad、ボタンビットマスク）
  - `SetVibration(uint32_t index, float left_motor, float right_motor)`

## 2. Direct3D 8 / Direct3D 9 → Metal レンダリング仕様

### 2.1 D3D8 と D3D9 の vtable 差異への対策（重要地雷）
`IDirect3DDevice8` と `IDirect3DDevice9` はメソッドの並び順と一部引数（例: D3D8 の `CreateTexture` には `pSharedHandle` がない、D3D8 の `SetVertexShader` に FVF 定数が渡される等）が異なる。
- **対策**: `d3d_common.hpp` に共通の `D3DDeviceState`（現在のテクスチャ、FVF、RenderState、TextureStageState、World/View/Projection 行列、ビューポート）を実装し、`d3d8.cpp` と `d3d9.cpp` はそれぞれ**正確な COM vtable インデックス**を持つ薄いアダプタとして `D3DDeviceState` を叩く構造にする。

### 2.2 FVF（Flexible Vertex Format）パーサ
東方原作の 2D スプライトは主に `D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1`、3D 背景は `D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1` を使用する。FVF ビットフラグから各要素オフセットとストライドを自動計算し、Metal 用の統一頂点構造体 `MetalVertex` へパックする：

```cpp
struct MetalVertex {
    float pos[4];     // XYZRHW (2D) または XYZ1 (3D)
    float color[4];   // D3DCOLOR (BGRA) を正規化 RGBA (0.0..1.0) に変換済み
    float uv[2];      // TEX1
};
```

- **色フォーマット変換注意**: `D3DCOLOR` はメモリ上でリトルエンディアン `B, G, R, A`（`0xAARRGGBB`）。変換時に R と B を取り違えないこと。
- **テクスチャ形式変換**: `D3DFMT_A8R8G8B8`, `D3DFMT_X8R8G8B8`, `D3DFMT_A4R4G4B4`, `D3DFMT_A1R5G5B5`, `D3DFMT_R5G6B5` をすべて `RGBA8888` へ展開してアップロードする。

### 2.3 Metal パイプライン (`Shaders.metal` / `MetalRenderBackend.mm`)
以下の組み合わせで `MTLRenderPipelineState`（PSO）を遅延生成＆キャッシュする：
1. **頂点シェーダ種別**:
   - `vs_2d_rhw`: 仮想解像度 `(viewport_w, viewport_h)` から Metal NDC `[-1, 1]`（Y 反転：`ndc_y = 1.0 - 2.0 * (y / h)`）へ変換。
   - `vs_3d_mvp`: `World * View * Projection` 行列乗算および頂点フォグ係数計算。
2. **フラグメントシェーダ種別**:
   - `fs_textured`: `tex.sample(samp, uv) * color`（`ALPHATESTENABLE` 時は `alpha < alpha_ref` で `discard_fragment()`、フォグ有効時は線形補間）。
   - `fs_untextured`: テクスチャ未バインド時は頂点カラー `color` のみ出力。
3. **ブレンドモード**:
   - `Opaque`（ブレンド無効）
   - `AlphaBlend`（`SrcAlpha`, `OneMinusSrcAlpha`）
   - `Additive`（`SrcAlpha`, `One` — 弾幕の光・レーザー演出で多用）
   - `Multiply`（`DestinationColor`, `Zero`）

## 3. DirectSound → `AVAudioEngine` 仕様 (`dsound.hpp`)

- **COM インターフェース**: `IDirectSound8` (`SetCooperativeLevel`, `CreateSoundBuffer`, `GetCaps`) および `IDirectSoundBuffer` (`Lock`, `Unlock`, `Play`, `Stop`, `GetCurrentPosition`, `SetCurrentPosition`, `GetStatus`, `SetVolume`, `SetPan`, `SetFrequency`, `DuplicateSoundBuffer`)。
- **リングバッファ `Lock` / `Unlock` の厳密実装**:
  - `dwOffset + dwBytes > buffer_size` のラップアラウンド時は、`ppvAudioPtr1`（末尾まで）と `ppvAudioPtr2`（先頭から残り）の2つのゲストメモリアドレスを正しく返すこと。BGM ストリーミング再生で必須。
- **ソフトウェアミキサー**:
  - 8bit/16bit、モノラル/ステレオ、任意サンプルレート（22.05kHz / 44.1kHz / 48kHz）を線形補間リサンプリングして 44.1kHz 16bit ステレオへ合成。
  - `SetVolume` のミリベル（`-10000` ～ `0`）を `pow(10.0, volume / 2000.0)` でリニアゲイン変換し、`int16_t` へ飽和クリッピング。
- **iOS 出力 (`AVAudioBackend.mm`)**: `AVAudioEngine` + `AVAudioSourceNode` でリアルタイムレンダーコールバックからミキサーをプルし、低遅延（約 10〜20ms）で再生する。

## 4. 入力システム統合仕様（DirectInput 8 / XInput / `winmm` / iOS デバイス）

### 4.1 Windows HLE 4系統の同時サポート

| DLL | 必須関数・インターフェース | データ構造 / 出力先 |
| :--- | :--- | :--- |
| **`dinput8.dll`** | `DirectInput8Create`, `EnumDevices`, `CreateDevice` (`GUID_SysKeyboard`, `GUID_SysMouse`, `GUID_SysJoystick`), `SetDataFormat`, `SetCooperativeLevel`, `SetProperty` (`DIPROP_RANGE`, `DIPROP_DEADZONE`), `GetCapabilities`, `Acquire`, `Unacquire`, `Poll`, `GetDeviceState` | Keyboard: `uint8_t[256]` (`0x80` = 押下)、Mouse: `DIMOUSESTATE` / `DIMOUSESTATE2`、Joystick: `DIJOYSTATE` / `DIJOYSTATE2`（軸 `0..65535` または `-1000..1000`、POV 角度 `0..35900` / 中立 `0xFFFFFFFF`、ボタン 32 個） |
| **`xinput1_4.dll` / `xinput1_3.dll` / `xinput9_1_0.dll`** | `XInputGetState`, `XInputSetState`, `XInputGetCapabilities`, `XInputEnable` | `XINPUT_STATE`（`wButtons`, `bLeftTrigger`, `bRightTrigger`, `sThumbLX/LY/RX/RY`）。`XInputSetState` の `wLeftMotorSpeed/wRightMotorSpeed` (`0..65535`) を `0.0..1.0` に正規化して `IInputBackend::SetVibration` へ転送 |
| **`winmm.dll`** | `joyGetNumDevs`, `joyGetDevCapsA/W`, `joyGetPos`, `joyGetPosEx` | `JOYINFOEX`（`dwXpos/dwYpos` `0..65535` 中立 `32767`、`dwButtons`、`dwPOV`） |
| **`user32.dll`** | `GetAsyncKeyState`, `GetKeyState`, `GetKeyboardState`, `GetCursorPos`, `WM_KEYDOWN/UP`, `WM_MOUSE*` | `IInputBackend` のキーボード／マウス状態と完全同期 |

### 4.2 iOS 実機入力 (`IOSInputBackend.mm`)

1. **物理ゲームコントローラ (`GCController` + `CoreHaptics`)**:
   - DualSense / DualShock 4 / Xbox Wireless / Nintendo Switch Pro / Joy-Con / Backbone・Razer Kishi 等の MFi コントローラを `GCControllerDidConnectNotification` / `DidDisconnectNotification` で動的検出（最大4台）。
   - `extendedGamepad` プロファイルから左/右スティック、D-Pad、`buttonA/B/X/Y`、`leftShoulder/rightShoulder`、`leftTrigger/rightTrigger`、`buttonMenu/buttonOptions` を取得。
   - **振動 (`CoreHaptics`)**: `controller.haptics?.createEngine(withLocality: .default)` で `CHHapticEngine` を保持し、`SetVibration` 呼び出し時に `CHHapticEventParameter(parameterID: .hapticIntensity, ...)` でリアルタイム再生する。
2. **外付け物理キーボード (`GCKeyboard`)**:
   - `GCKeyboard.coalesced?.keyboardInput` の `keyChangedHandler` を購読し、`GCKeyCode` → `DIK_*` および `VK_*` の完全変換テーブルで即時反映。
3. **外付け物理マウス (`GCMouse`)**:
   - `GCMouse.coalesced?.mouseInput` から相対移動 `delta`・左右中ボタン・スクロールホイールを取得し、DirectInput マウスと仮想カーソル位置へ反映。
4. **タッチ操作（3モード切替）**:
   - **STG 相対ドラッグモード**: 画面任意領域の指ドラッグ移動量を閾値判定して `DIK_UP/DOWN/LEFT/RIGHT` へ変換＋右側に仮想ボタン（`Z` ショット、`X` ボム、`LShift` 低速トグル、`Esc` ポーズ）。
   - **仮想ゲームパッドモード**: 仮想十字キー／アナログスティック＋ABXY/L/R/Start ボタン。
   - **トラックパッド型仮想マウスモード**: 1本指ドラッグ＝カーソル移動、タップ＝左クリック、2本指タップ＝右クリック、ソフトキーボード表示ボタン。

### 4.3 ゲーム別入力プロファイル JSON スキーマ (`InputProfileStore.swift`)

保存先: `Documents/Profiles/<exe_sha256_prefix>.json`

```json
{
  "preset": "touhou_stg",
  "controllerMode": "keyboard_map",
  "deadzone": 0.18,
  "hapticsEnabled": true,
  "autoHideVirtualPad": true,
  "touchMode": "stg_relative_drag",
  "virtualPadOpacity": 0.55,
  "turboButtons": ["DIK_Z"],
  "buttonBindings": {
    "buttonA": "DIK_Z",
    "buttonB": "DIK_X",
    "leftShoulder": "DIK_LSHIFT",
    "buttonMenu": "DIK_ESCAPE"
  }
}
```
