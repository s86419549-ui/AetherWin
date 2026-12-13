import Foundation
import Combine

@MainActor
final class JITDetector: ObservableObject {
    @Published private(set) var isJITEnabled: Bool = false

    init() {
        refresh()
    }

    func refresh() {
        isJITEnabled = AetherWinRunner.isJITEnabled()
    }
}
