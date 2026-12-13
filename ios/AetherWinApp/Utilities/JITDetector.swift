import Foundation
import Combine

@MainActor
final class JITDetector: ObservableObject {
    @Published private(set) var isJITEnabled: Bool = false
    @Published private(set) var isJITPoolPrepared: Bool = false
    @Published private(set) var statusDetail: String = ""

    var stikDebugURL: URL? {
        let pid = AetherWinRunner.currentProcessID()
        return URL(string: "stikdebug://enable-jit?bundle-id=com.aetherwin.app&pid=\(pid)&script-name=universal.js")
    }

    init() {
        refresh()
    }

    func refresh() {
        isJITEnabled = AetherWinRunner.isJITEnabled()
        if isJITEnabled && !AetherWinRunner.isJITPoolPrepared() {
            _ = AetherWinRunner.prepareJITPool()
        }
        isJITPoolPrepared = AetherWinRunner.isJITPoolPrepared()
        statusDetail = AetherWinRunner.jitStatusDetail()
    }
}
