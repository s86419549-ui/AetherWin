import SwiftUI

struct ControllerMappingView: View {
    let gameName: String
    let exeURL: URL
    var onProfileApplied: ((InputProfile) -> Void)?

    @Environment(\.dismiss) private var dismiss
    @State private var profile: InputProfile
    @State private var connectedControllers: [String] = []
    @State private var hasKeyboard: Bool = false
    @State private var hasMouse: Bool = false

    private let availableKeys = [
        "DIK_Z", "DIK_X", "DIK_C", "DIK_V",
        "DIK_LSHIFT", "DIK_SPACE", "DIK_RETURN", "DIK_ESCAPE"
    ]

    init(gameName: String, exeURL: URL, onProfileApplied: ((InputProfile) -> Void)? = nil) {
        self.gameName = gameName
        self.exeURL = exeURL
        self.onProfileApplied = onProfileApplied
        _profile = State(initialValue: InputProfileStore.shared.loadProfile(for: exeURL))
    }

    var body: some View {
        NavigationStack {
            Form {
                Section("接続中入力デバイス") {
                    if connectedControllers.isEmpty {
                        Label("ゲームコントローラ未接続（仮想パッド使用）", systemImage: "gamecontroller")
                            .foregroundStyle(.secondary)
                    } else {
                        ForEach(connectedControllers, id: \.self) { name in
                            Label(name, systemImage: "gamecontroller.fill")
                                .foregroundStyle(.green)
                        }
                    }
                    HStack {
                        Label(hasKeyboard ? "物理キーボード接続中" : "キーボード未接続",
                              systemImage: "keyboard")
                            .foregroundStyle(hasKeyboard ? .green : .secondary)
                        Spacer()
                        Label(hasMouse ? "マウス接続中" : "マウス未接続",
                              systemImage: "computermouse")
                            .foregroundStyle(hasMouse ? .green : .secondary)
                    }
                    .font(.caption)
                }

                Section("プリセット") {
                    CustomSegmentedControl(items: InputPreset.allCases, selection: $profile.preset) {
                        $0.displayName
                    }
                    .onChange(of: profile.preset) { _, newPreset in
                        profile = InputProfile.presetDefault(newPreset)
                    }
                }

                Section("タッチ操作モード") {
                    CustomSegmentedControl(items: TouchMode.allCases, selection: $profile.touchMode) {
                        $0.displayName
                    }
                    VStack(alignment: .leading) {
                        Text("仮想パッド透明度: \(Int(profile.virtualPadOpacity * 100))%")
                            .font(.subheadline)
                        Slider(value: $profile.virtualPadOpacity, in: 0.15...0.95)
                    }
                    Toggle("物理コントローラ接続時に仮想パッドを隠す", isOn: $profile.autoHideVirtualPad)
                }

                Section("コントローラ動作・振動") {
                    CustomSegmentedControl(items: ControllerMode.allCases, selection: $profile.controllerMode) {
                        $0.displayName
                    }
                    VStack(alignment: .leading) {
                        Text("スティック デッドゾーン: \(String(format: "%.2f", profile.deadzone))")
                            .font(.subheadline)
                        Slider(value: $profile.deadzone, in: 0.02...0.45)
                    }
                    Toggle("振動フィードバック (CoreHaptics)", isOn: $profile.hapticsEnabled)
                }

                Section("ボタン割り当て & 連射") {
                    bindingRow(label: "A ボタン (ショット)", key: "buttonA")
                    bindingRow(label: "B ボタン (ボム)", key: "buttonB")
                    bindingRow(label: "L1 / LB (低速移動)", key: "leftShoulder")
                    bindingRow(label: "Menu / Start (ポーズ)", key: "buttonMenu")

                    Toggle("Z キー連射 (ターボ)", isOn: Binding(
                        get: { profile.turboButtons.contains("DIK_Z") },
                        set: { enabled in
                            if enabled {
                                if !profile.turboButtons.contains("DIK_Z") {
                                    profile.turboButtons.append("DIK_Z")
                                }
                            } else {
                                profile.turboButtons.removeAll { $0 == "DIK_Z" }
                            }
                        }
                    ))
                }
            }
            .navigationTitle(gameName)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("閉じる") { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button("保存") {
                        InputProfileStore.shared.saveProfile(profile, for: exeURL)
                        onProfileApplied?(profile)
                        dismiss()
                    }
                }
            }
            .onAppear {
                refreshDevices()
            }
        }
    }

    @ViewBuilder
    private func bindingRow(label: String, key: String) -> some View {
        let current = profile.buttonBindings[key] ?? "DIK_Z"
        Menu {
            ForEach(availableKeys, id: \.self) { dik in
                Button(dik) {
                    profile.buttonBindings[key] = dik
                }
            }
        } label: {
            HStack {
                Text(label)
                    .foregroundStyle(.primary)
                Spacer()
                Text(current)
                    .foregroundStyle(.secondary)
                    .font(.monospaced(.caption)())
            }
        }
    }

    private func refreshDevices() {
        connectedControllers = AetherWinRunner.connectedControllerNames()
        hasKeyboard = AetherWinRunner.isPhysicalKeyboardConnected()
        hasMouse = AetherWinRunner.isPhysicalMouseConnected()
    }
}
