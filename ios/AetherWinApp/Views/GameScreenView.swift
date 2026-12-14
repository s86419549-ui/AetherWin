import SwiftUI
import MetalKit

enum ScreenAspectMode: String, CaseIterable, Identifiable {
    case aspect4x3 = "4:3"
    case aspect16x9 = "16:9"
    case integer = "整数倍"

    var id: String { rawValue }
}

private struct MetalGameView: UIViewRepresentable {
    let runner: AetherWinRunner

    func makeUIView(context: Context) -> MTKView {
        let view = MTKView()
        view.backgroundColor = .black
        runner.attachMetalView(view)
        return view
    }

    func updateUIView(_ uiView: MTKView, context: Context) {}
}

struct GameScreenView: View {
    let gameName: String
    let exeURL: URL

    @Environment(\.dismiss) private var dismiss
    @State private var runner = AetherWinRunner()
    @State private var profile: InputProfile
    @State private var aspectMode: ScreenAspectMode = .aspect4x3
    @State private var fpsText: String = "0.0 FPS"
    @State private var isPaused: Bool = false
    @State private var showSettings: Bool = false
    @State private var showLogs: Bool = false
    @State private var showLogViewerSheet: Bool = false
    @State private var activeLogURL: URL?
    @State private var logLines: [String] = []
    @State private var errorMessage: String?
    @State private var hasPhysicalController: Bool = false
    @State private var lastDragLocation: CGPoint?

    private let fpsTimer = Timer.publish(every: 0.5, on: .main, in: .common).autoconnect()

    init(gameName: String, exeURL: URL) {
        self.gameName = gameName
        self.exeURL = exeURL
        _profile = State(initialValue: InputProfileStore.shared.loadProfile(for: exeURL))
    }

    var body: some View {
        GeometryReader { geo in
            let isLandscape = geo.size.width > geo.size.height
            ZStack {
                Color.black.ignoresSafeArea()

                if isLandscape {
                    gameViewport(maxSize: geo.size)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                    if shouldShowVirtualPad {
                        virtualControlsOverlay
                    }
                } else {
                    VStack(spacing: 8) {
                        gameViewport(maxSize: CGSize(width: geo.size.width, height: geo.size.height * 0.52))
                            .padding(.top, 44)
                        if shouldShowVirtualPad {
                            virtualControlsOverlay
                                .frame(maxHeight: .infinity)
                        } else {
                            Spacer()
                        }
                    }
                }

                VStack {
                    topHUD
                    if showLogs {
                        logDrawer
                    }
                    Spacer()
                }
                .padding(.horizontal, 12)
                .padding(.top, 8)
            }
        }
        .statusBarHidden(true)
        .onAppear { startEmulation() }
        .onDisappear {
            runner.stop()
            SessionLogger.shared.endSession()
        }
        .onReceive(fpsTimer) { _ in
            fpsText = String(format: "%.1f FPS", runner.currentFPS)
            hasPhysicalController = !AetherWinRunner.connectedControllerNames().isEmpty
        }
        .sheet(isPresented: $showSettings) {
            ControllerMappingView(gameName: gameName, exeURL: exeURL) { updated in
                profile = updated
                runner.applyInputProfileJSON(InputProfileStore.shared.encodeToJSONString(updated))
            }
        }
        .sheet(isPresented: $showLogViewerSheet) {
            LogViewerView(initialURL: activeLogURL ?? SessionLogger.shared.latestLogURL)
        }
        .alert("起動エラー", isPresented: Binding(
            get: { errorMessage != nil },
            set: { if !$0 { errorMessage = nil } }
        )) {
            Button("戻る") { dismiss() }
        } message: {
            Text(errorMessage ?? "")
        }
    }

    private var shouldShowVirtualPad: Bool {
        !(profile.autoHideVirtualPad && hasPhysicalController)
    }

    @ViewBuilder
    private func gameViewport(maxSize: CGSize) -> some View {
        let ratio: CGFloat = (aspectMode == .aspect16x9) ? (16.0 / 9.0) : (4.0 / 3.0)
        let targetW = min(maxSize.width, maxSize.height * ratio)
        let targetH = targetW / ratio
        MetalGameView(runner: runner)
            .frame(width: max(targetW, 1), height: max(targetH, 1))
            .clipped()
    }

    private var topHUD: some View {
        HStack(spacing: 8) {
            Text(fpsText)
                .font(.caption.monospacedDigit().bold())
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(.ultraThinMaterial, in: Capsule())

            Text(runner.architectureName)
                .font(.caption2)
                .padding(.horizontal, 8)
                .padding(.vertical, 4)
                .background(.ultraThinMaterial, in: Capsule())

            Spacer()

            Button {
                let all = ScreenAspectMode.allCases
                if let idx = all.firstIndex(of: aspectMode) {
                    aspectMode = all[(idx + 1) % all.count]
                }
            } label: {
                Text(aspectMode.rawValue)
                    .font(.caption.bold())
                    .padding(.horizontal, 8)
                    .padding(.vertical, 5)
                    .background(.ultraThinMaterial, in: Capsule())
            }

            Button { showLogs.toggle() } label: {
                Image(systemName: "terminal")
                    .padding(6)
                    .background(.ultraThinMaterial, in: Circle())
            }

            Button { showLogViewerSheet = true } label: {
                Image(systemName: "doc.text.magnifyingglass")
                    .padding(6)
                    .background(.ultraThinMaterial, in: Circle())
            }

            Button { showSettings = true } label: {
                Image(systemName: "gamecontroller")
                    .padding(6)
                    .background(.ultraThinMaterial, in: Circle())
            }

            Button {
                isPaused.toggle()
                if isPaused { runner.pause() } else { runner.start() }
            } label: {
                Image(systemName: isPaused ? "play.fill" : "pause.fill")
                    .padding(6)
                    .background(.ultraThinMaterial, in: Circle())
            }

            Button {
                runner.stop()
                dismiss()
            } label: {
                Image(systemName: "xmark")
                    .padding(6)
                    .background(.ultraThinMaterial, in: Circle())
            }
        }
        .foregroundStyle(.white)
    }

    private var logDrawer: some View {
        VStack(spacing: 4) {
            HStack {
                Text("ライブ診断ログ")
                    .font(.caption2.bold())
                    .foregroundStyle(.white.opacity(0.8))
                Spacer()
                Button {
                    showLogViewerSheet = true
                } label: {
                    Label("詳細 / 共有", systemImage: "square.and.arrow.up")
                        .font(.caption2.bold())
                }
                .buttonStyle(.bordered)
                .tint(.cyan)
            }
            .padding(.horizontal, 8)
            .padding(.top, 6)

            ScrollView {
                LazyVStack(alignment: .leading, spacing: 2) {
                    ForEach(Array(logLines.enumerated()), id: \.offset) { _, line in
                        Text(line)
                            .font(.system(size: 10, design: .monospaced))
                            .foregroundStyle(.green)
                    }
                }
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, 8)
                .padding(.bottom, 6)
            }
        }
        .frame(height: 150)
        .background(Color.black.opacity(0.82), in: RoundedRectangle(cornerRadius: 10))
    }

    @ViewBuilder
    private var virtualControlsOverlay: some View {
        HStack {
            // Left region: STG drag / D-Pad / Trackpad
            ZStack {
                RoundedRectangle(cornerRadius: 16)
                    .fill(Color.white.opacity(0.06 * profile.virtualPadOpacity))
                    .overlay(
                        RoundedRectangle(cornerRadius: 16)
                            .stroke(Color.white.opacity(0.18 * profile.virtualPadOpacity), lineWidth: 1)
                    )
                Text(profile.touchMode.displayName)
                    .font(.caption2)
                    .foregroundStyle(.white.opacity(0.45))
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { val in
                        if profile.touchMode == .virtualTrackpad {
                            if let prev = lastDragLocation {
                                runner.sendTouchDeltaX(Float(val.location.x - prev.x),
                                                       deltaY: Float(val.location.y - prev.y))
                            }
                            lastDragLocation = val.location
                        } else {
                            let dx = val.translation.width
                            let dy = val.translation.height
                            updateDirectionalKeys(dx: dx, dy: dy)
                        }
                    }
                    .onEnded { _ in
                        lastDragLocation = nil
                        clearDirectionalKeys()
                    }
            )

            // Right region: Action buttons
            VStack(spacing: 12) {
                HStack(spacing: 12) {
                    virtualKeyButton(title: "ESC", dik: 0x01, color: .gray)
                    virtualKeyButton(title: "SLOW", dik: 0x2A, color: .blue)
                }
                HStack(spacing: 12) {
                    virtualKeyButton(title: "X", dik: 0x2D, color: .orange)
                    virtualKeyButton(title: "Z", dik: 0x2C, color: .red)
                }
            }
            .padding(12)
            .opacity(profile.virtualPadOpacity)
        }
        .padding(8)
    }

    private func virtualKeyButton(title: String, dik: UInt8, color: Color) -> some View {
        Text(title)
            .font(.headline.bold())
            .foregroundStyle(.white)
            .frame(width: 64, height: 64)
            .background(color.opacity(0.55), in: Circle())
            .overlay(Circle().stroke(Color.white.opacity(0.4), lineWidth: 1.5))
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { _ in
                        if profile.touchMode == .virtualTrackpad && dik == 0x2C {
                            runner.sendVirtualMouseButton(0, pressed: true)
                        } else {
                            runner.sendVirtualKey(dik, pressed: true)
                        }
                    }
                    .onEnded { _ in
                        if profile.touchMode == .virtualTrackpad && dik == 0x2C {
                            runner.sendVirtualMouseButton(0, pressed: false)
                        } else {
                            runner.sendVirtualKey(dik, pressed: false)
                        }
                    }
            )
    }

    private func updateDirectionalKeys(dx: CGFloat, dy: CGFloat) {
        let threshold: CGFloat = 12
        runner.sendVirtualKey(0xCB, pressed: dx < -threshold)  // LEFT
        runner.sendVirtualKey(0xCD, pressed: dx > threshold)   // RIGHT
        runner.sendVirtualKey(0xC8, pressed: dy < -threshold)  // UP
        runner.sendVirtualKey(0xD0, pressed: dy > threshold)   // DOWN
    }

    private func clearDirectionalKeys() {
        runner.sendVirtualKey(0xCB, pressed: false)
        runner.sendVirtualKey(0xCD, pressed: false)
        runner.sendVirtualKey(0xC8, pressed: false)
        runner.sendVirtualKey(0xD0, pressed: false)
    }

    private func startEmulation() {
        activeLogURL = SessionLogger.shared.startSession(for: exeURL)
        runner.onLogMessage = { line in
            logLines.append(line)
            if logLines.count > 200 { logLines.removeFirst(logLines.count - 200) }
        }
        runner.onProcessExited = { code in
            let exitLine = "[EXIT] Process exited with code \(code)"
            logLines.append(exitLine)
            SessionLogger.shared.appendLine(exitLine)
        }
        runner.applyInputProfileJSON(InputProfileStore.shared.encodeToJSONString(profile))
        do {
            try runner.loadExecutable(atPath: exeURL.path)
            runner.start()
        } catch {
            let errText = error.localizedDescription
            SessionLogger.shared.appendLine("[ERR] Launch failed: \(errText)")
            errorMessage = errText
        }
    }
}
