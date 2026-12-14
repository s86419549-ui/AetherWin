import SwiftUI

@main
struct AetherWinApp: App {
    init() {
        SessionLogger.shared.installCrashHandlers()
    }

    var body: some Scene {
        WindowGroup {
            LibraryView()
        }
    }
}
