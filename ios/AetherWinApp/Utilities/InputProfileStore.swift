import Foundation
import CryptoKit

enum ControllerMode: String, Codable, CaseIterable, Identifiable {
    case keyboardMap = "keyboard_map"
    case xinputGamepad = "xinput_gamepad"

    var id: String { rawValue }
    var displayName: String {
        switch self {
        case .keyboardMap: return "キーボード変換"
        case .xinputGamepad: return "XInput直結"
        }
    }
}

enum TouchMode: String, Codable, CaseIterable, Identifiable {
    case stgRelativeDrag = "stg_relative_drag"
    case virtualGamepad = "virtual_gamepad"
    case virtualTrackpad = "virtual_trackpad"

    var id: String { rawValue }
    var displayName: String {
        switch self {
        case .stgRelativeDrag: return "STG相対"
        case .virtualGamepad: return "仮想パッド"
        case .virtualTrackpad: return "トラックパッド"
        }
    }
}

enum InputPreset: String, Codable, CaseIterable, Identifiable {
    case touhouStg = "touhou_stg"
    case standardGamepad = "standard_gamepad"
    case mouseKeyboard = "mouse_keyboard"

    var id: String { rawValue }
    var displayName: String {
        switch self {
        case .touhouStg: return "東方STG"
        case .standardGamepad: return "標準パッド"
        case .mouseKeyboard: return "マウス/KB"
        }
    }
}

struct InputProfile: Codable, Equatable {
    var preset: InputPreset
    var controllerMode: ControllerMode
    var deadzone: Double
    var hapticsEnabled: Bool
    var autoHideVirtualPad: Bool
    var touchMode: TouchMode
    var virtualPadOpacity: Double
    var turboButtons: [String]
    var buttonBindings: [String: String]
    var profileSchemaVersion: Int?

    static let currentSchemaVersion = 2

    static func presetDefault(_ preset: InputPreset) -> InputProfile {
        switch preset {
        case .touhouStg:
            return InputProfile(
                preset: .touhouStg,
                controllerMode: .keyboardMap,
                deadzone: 0.18,
                hapticsEnabled: true,
                autoHideVirtualPad: true,
                touchMode: .stgRelativeDrag,
                virtualPadOpacity: 0.55,
                turboButtons: [],
                buttonBindings: [
                    "buttonA": "DIK_Z",
                    "buttonB": "DIK_X",
                    "leftShoulder": "DIK_LSHIFT",
                    "buttonMenu": "DIK_ESCAPE"
                ],
                profileSchemaVersion: currentSchemaVersion
            )
        case .standardGamepad:
            return InputProfile(
                preset: .standardGamepad,
                controllerMode: .xinputGamepad,
                deadzone: 0.15,
                hapticsEnabled: true,
                autoHideVirtualPad: true,
                touchMode: .virtualGamepad,
                virtualPadOpacity: 0.60,
                turboButtons: [],
                buttonBindings: [
                    "buttonA": "DIK_Z",
                    "buttonB": "DIK_X",
                    "leftShoulder": "DIK_LSHIFT",
                    "buttonMenu": "DIK_ESCAPE"
                ],
                profileSchemaVersion: currentSchemaVersion
            )
        case .mouseKeyboard:
            return InputProfile(
                preset: .mouseKeyboard,
                controllerMode: .keyboardMap,
                deadzone: 0.12,
                hapticsEnabled: false,
                autoHideVirtualPad: false,
                touchMode: .virtualTrackpad,
                virtualPadOpacity: 0.50,
                turboButtons: [],
                buttonBindings: [
                    "buttonA": "DIK_RETURN",
                    "buttonB": "DIK_ESCAPE",
                    "leftShoulder": "DIK_LSHIFT",
                    "buttonMenu": "DIK_ESCAPE"
                ],
                profileSchemaVersion: currentSchemaVersion
            )
        }
    }
}

final class InputProfileStore {
    static let shared = InputProfileStore()

    private var profilesDir: URL {
        let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first!
        let dir = docs.appendingPathComponent("Profiles", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    func profileID(for exeURL: URL) -> String {
        if let data = try? Data(contentsOf: exeURL, options: .mappedIfSafe) {
            let digest = SHA256.hash(data: data.prefix(1024 * 1024))
            return digest.map { String(format: "%02x", $0) }.joined().prefix(16).description
        }
        let fallback = Data(exeURL.lastPathComponent.utf8)
        let digest = SHA256.hash(data: fallback)
        return digest.map { String(format: "%02x", $0) }.joined().prefix(16).description
    }

    func loadProfile(for exeURL: URL) -> InputProfile {
        let url = profilesDir.appendingPathComponent("\(profileID(for: exeURL)).json")
        guard let data = try? Data(contentsOf: url),
              var profile = try? JSONDecoder().decode(InputProfile.self, from: data) else {
            return InputProfile.presetDefault(.touhouStg)
        }
        // Migrate legacy v1 Touhou STG preset that defaulted turboButtons to ["DIK_Z"].
        if profile.profileSchemaVersion == nil &&
            profile.preset == .touhouStg &&
            profile.turboButtons == ["DIK_Z"] {
            profile.turboButtons = []
            profile.profileSchemaVersion = InputProfile.currentSchemaVersion
            saveProfile(profile, for: exeURL)
        }
        return profile
    }

    func saveProfile(_ profile: InputProfile, for exeURL: URL) {
        let url = profilesDir.appendingPathComponent("\(profileID(for: exeURL)).json")
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        if let data = try? encoder.encode(profile) {
            try? data.write(to: url, options: .atomic)
        }
    }

    func encodeToJSONString(_ profile: InputProfile) -> String {
        let encoder = JSONEncoder()
        if let data = try? encoder.encode(profile),
           let str = String(data: data, encoding: .utf8) {
            return str
        }
        return "{}"
    }
}
