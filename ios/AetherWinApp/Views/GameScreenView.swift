import SwiftUI
import MetalKit
import UIKit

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
        view.framebufferOnly = true
        view.contentScaleFactor = min(UIScreen.main.scale, 2.0)
        runner.attachMetalView(view)
        return view
    }

    func updateUIView(_ uiView: MTKView, context: Context) {}
}

private final class VirtualPadUIView: UIView {
    var runner: AetherWinRunner?
    var touchMode: TouchMode = .stgRelativeDrag
    var controllerMode: ControllerMode = .keyboardMap
    var deadzone: Double = 0.15
    var padOpacity: Double = 0.55

    private let bgLayer = CAShapeLayer()
    private let titleLabel = UILabel()
    private var activeTouch: UITouch?
    private var touchAnchorPoint: CGPoint = .zero
    private var lastPoint: CGPoint = .zero
    private var sentLeft = false
    private var sentRight = false
    private var sentUp = false
    private var sentDown = false

    override init(frame: CGRect) {
        super.init(frame: frame)
        isMultipleTouchEnabled = true
        backgroundColor = .clear
        layer.addSublayer(bgLayer)
        titleLabel.font = UIFont.systemFont(ofSize: 11, weight: .regular)
        titleLabel.textAlignment = .center
        titleLabel.isUserInteractionEnabled = false
        addSubview(titleLabel)
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        let path = UIBezierPath(roundedRect: bounds, cornerRadius: 16)
        bgLayer.path = path.cgPath
        bgLayer.fillColor = UIColor.white.withAlphaComponent(0.06 * padOpacity).cgColor
        bgLayer.strokeColor = UIColor.white.withAlphaComponent(0.18 * padOpacity).cgColor
        bgLayer.lineWidth = 1.0
        titleLabel.frame = bounds
    }

    func updateAppearance() {
        titleLabel.text = touchMode.displayName
        titleLabel.textColor = UIColor.white.withAlphaComponent(0.45)
        setNeedsLayout()
    }

    override func willMove(toWindow newWindow: UIWindow?) {
        super.willMove(toWindow: newWindow)
        if newWindow == nil {
            resetTouch()
        }
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        guard activeTouch == nil, let t = touches.first else { return }
        activeTouch = t
        let loc = t.location(in: self)
        touchAnchorPoint = (touchMode == .virtualGamepad) ? CGPoint(x: bounds.midX, y: bounds.midY) : loc
        lastPoint = loc
        if touchMode == .virtualGamepad {
            handleDirectional(loc: loc)
        }
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        guard let t = activeTouch, touches.contains(t) else { return }
        let loc = t.location(in: self)
        if !bounds.insetBy(dx: -24, dy: -24).contains(loc) {
            resetTouch()
            return
        }
        if touchMode == .virtualTrackpad {
            runner?.sendTouchDeltaX(Float(loc.x - lastPoint.x), deltaY: Float(loc.y - lastPoint.y))
            lastPoint = loc
        } else {
            handleDirectional(loc: loc)
        }
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        guard let t = activeTouch, touches.contains(t) else { return }
        resetTouch()
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        if let t = activeTouch, touches.contains(t) {
            resetTouch()
        } else if activeTouch != nil {
            resetTouch()
        }
    }

    private func handleDirectional(loc: CGPoint) {
        let radius: CGFloat = 48.0
        let rawX = max(-1.0, min(1.0, (loc.x - touchAnchorPoint.x) / radius))
        let rawY = max(-1.0, min(1.0, (loc.y - touchAnchorPoint.y) / radius))
        let dz = max(deadzone, 0.15)
        let fx = abs(rawX) < dz ? 0.0 : rawX
        let fy = abs(rawY) < dz ? 0.0 : rawY

        if touchMode == .virtualGamepad && controllerMode == .xinputGamepad {
            runner?.sendVirtualGamepadLeftStickX(Float(fx), y: Float(-fy))
        }
        sendDirectionStates(left: fx < 0.0, right: fx > 0.0, up: fy < 0.0, down: fy > 0.0)
    }

    private func sendDirectionStates(left: Bool, right: Bool, up: Bool, down: Bool) {
        if sentLeft != left { sentLeft = left; runner?.sendVirtualKey(0xCB, pressed: left) }
        if sentRight != right { sentRight = right; runner?.sendVirtualKey(0xCD, pressed: right) }
        if sentUp != up { sentUp = up; runner?.sendVirtualKey(0xC8, pressed: up) }
        if sentDown != down { sentDown = down; runner?.sendVirtualKey(0xD0, pressed: down) }
    }

    private func resetTouch() {
        activeTouch = nil
        runner?.sendVirtualGamepadLeftStickX(0.0, y: 0.0)
        sendDirectionStates(left: false, right: false, up: false, down: false)
    }
}

private struct VirtualTouchPadRepresentable: UIViewRepresentable {
    let runner: AetherWinRunner
    let touchMode: TouchMode
    let controllerMode: ControllerMode
    let deadzone: Double
    let opacity: Double

    func makeUIView(context: Context) -> VirtualPadUIView {
        let v = VirtualPadUIView()
        v.runner = runner
        v.touchMode = touchMode
        v.controllerMode = controllerMode
        v.deadzone = deadzone
        v.padOpacity = opacity
        v.updateAppearance()
        return v
    }

    func updateUIView(_ uiView: VirtualPadUIView, context: Context) {
        uiView.runner = runner
        uiView.touchMode = touchMode
        uiView.controllerMode = controllerMode
        uiView.deadzone = deadzone
        uiView.padOpacity = opacity
        uiView.updateAppearance()
    }
}

private final class VirtualKeyButtonUIView: UIView {
    var runner: AetherWinRunner?
    var titleText: String = ""
    var dikCode: UInt8 = 0
    var baseColor: UIColor = .gray
    var useMouseLeft: Bool = false

    private let circleLayer = CAShapeLayer()
    private let label = UILabel()
    private var activeTouch: UITouch?
    private var isPressed = false

    override init(frame: CGRect) {
        super.init(frame: frame)
        isMultipleTouchEnabled = true
        backgroundColor = .clear
        layer.addSublayer(circleLayer)
        label.font = UIFont.boldSystemFont(ofSize: 17)
        label.textColor = .white
        label.textAlignment = .center
        label.isUserInteractionEnabled = false
        addSubview(label)
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        let path = UIBezierPath(ovalIn: bounds)
        circleLayer.path = path.cgPath
        circleLayer.fillColor = baseColor.withAlphaComponent(isPressed ? 0.85 : 0.55).cgColor
        circleLayer.strokeColor = UIColor.white.withAlphaComponent(0.4).cgColor
        circleLayer.lineWidth = 1.5
        label.frame = bounds
    }

    func updateAppearance() {
        label.text = titleText
        setNeedsLayout()
    }

    override func willMove(toWindow newWindow: UIWindow?) {
        super.willMove(toWindow: newWindow)
        if newWindow == nil {
            setPressed(false)
            activeTouch = nil
        }
    }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
        guard activeTouch == nil, let t = touches.first else { return }
        activeTouch = t
        setPressed(true)
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
        guard let t = activeTouch, touches.contains(t) else { return }
        let loc = t.location(in: self)
        if !bounds.insetBy(dx: -16, dy: -16).contains(loc) {
            activeTouch = nil
            setPressed(false)
        }
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) {
        guard let t = activeTouch, touches.contains(t) else { return }
        activeTouch = nil
        setPressed(false)
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) {
        if activeTouch != nil {
            activeTouch = nil
            setPressed(false)
        }
    }

    private func setPressed(_ pressed: Bool) {
        guard isPressed != pressed else { return }
        isPressed = pressed
        if useMouseLeft {
            runner?.sendVirtualMouseButton(0, pressed: pressed)
        } else {
            runner?.sendVirtualKey(dikCode, pressed: pressed)
        }
        setNeedsLayout()
    }
}

private struct VirtualKeyButtonRepresentable: UIViewRepresentable {
    let runner: AetherWinRunner
    let title: String
    let dik: UInt8
    let color: UIColor
    let useMouseLeft: Bool

    func makeUIView(context: Context) -> VirtualKeyButtonUIView {
        let v = VirtualKeyButtonUIView()
        v.runner = runner
        v.titleText = title
        v.dikCode = dik
        v.baseColor = color
        v.useMouseLeft = useMouseLeft
        v.updateAppearance()
        return v
    }

    func updateUIView(_ uiView: VirtualKeyButtonUIView, context: Context) {
        uiView.runner = runner
        uiView.titleText = title
        uiView.dikCode = dik
        uiView.baseColor = color
        uiView.useMouseLeft = useMouseLeft
        uiView.updateAppearance()
    }
}

struct GameScreenView: View {
    let gameName: String
    let exeURL: URL

    @Environment(\.dismiss) private var dismiss
    @Environment(\.scenePhase) private var scenePhase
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
    @State private var dumpPendingFeedback: Bool = false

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
            runner.releaseAllInputs()
            runner.stop()
            SessionLogger.shared.endSession()
        }
        .onChange(of: scenePhase) { _, newPhase in
            if newPhase != .active {
                runner.releaseAllInputs()
            }
        }
        .onChange(of: showLogs) { _, visible in
            if visible {
                runner.releaseAllInputs()
                logLines = runner.recentLogLines()
            }
        }
        .onChange(of: showSettings) { _, visible in
            if visible { runner.releaseAllInputs() }
        }
        .onChange(of: showLogViewerSheet) { _, visible in
            if visible { runner.releaseAllInputs() }
        }
        .onChange(of: isPaused) { _, paused in
            if paused { runner.releaseAllInputs() }
        }
        .onChange(of: shouldShowVirtualPad) { _, shown in
            if !shown { runner.releaseAllInputs() }
        }
        .onReceive(fpsTimer) { _ in
            fpsText = String(format: "%.1f FPS", runner.currentFPS)
            hasPhysicalController = !AetherWinRunner.connectedControllerNames().isEmpty
            if showLogs {
                logLines = runner.recentLogLines()
            }
        }
        .sheet(isPresented: $showSettings) {
            ControllerMappingView(gameName: gameName, exeURL: exeURL) { updated in
                profile = updated
                runner.applyInputProfileJSON(InputProfileStore.shared.encodeToJSONString(updated))
            }
        }
        .sheet(isPresented: $showLogViewerSheet) {
            LogViewerView(
                initialURL: activeLogURL ?? SessionLogger.shared.latestLogURL,
                onRequestFrameDump: { triggerManualFrameDump() }
            )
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

            Button { triggerManualFrameDump() } label: {
                Image(systemName: dumpPendingFeedback ? "checkmark.circle.fill" : "camera.viewfinder")
                    .foregroundStyle(dumpPendingFeedback ? .green : .white)
                    .padding(6)
                    .background(.ultraThinMaterial, in: Circle())
            }
            .accessibilityLabel("1フレーム詳細ダンプ")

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
                if isPaused {
                    runner.releaseAllInputs()
                    runner.pause()
                } else {
                    runner.start()
                }
            } label: {
                Image(systemName: isPaused ? "play.fill" : "pause.fill")
                    .padding(6)
                    .background(.ultraThinMaterial, in: Circle())
            }

            Button {
                runner.releaseAllInputs()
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
                    triggerManualFrameDump()
                } label: {
                    Label(dumpPendingFeedback ? "ダンプ予約済" : "1フレーム詳細ダンプ",
                          systemImage: dumpPendingFeedback ? "checkmark.circle.fill" : "camera.viewfinder")
                        .font(.caption2.bold())
                }
                .buttonStyle(.bordered)
                .tint(dumpPendingFeedback ? .green : .orange)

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
            VirtualTouchPadRepresentable(
                runner: runner,
                touchMode: profile.touchMode,
                controllerMode: profile.controllerMode,
                deadzone: profile.deadzone,
                opacity: profile.virtualPadOpacity
            )
            .frame(maxWidth: .infinity, maxHeight: .infinity)

            // Right region: Action buttons
            VStack(spacing: 12) {
                HStack(spacing: 12) {
                    virtualKeyButton(title: "ESC", dik: 0x01, color: .systemGray)
                    virtualKeyButton(title: "SLOW", dik: 0x2A, color: .systemBlue)
                }
                HStack(spacing: 12) {
                    virtualKeyButton(title: "X", dik: 0x2D, color: .systemOrange)
                    virtualKeyButton(title: "Z", dik: 0x2C, color: .systemRed)
                }
            }
            .padding(12)
            .opacity(profile.virtualPadOpacity)
        }
        .padding(8)
    }

    private func virtualKeyButton(title: String, dik: UInt8, color: UIColor) -> some View {
        VirtualKeyButtonRepresentable(
            runner: runner,
            title: title,
            dik: dik,
            color: color,
            useMouseLeft: (profile.touchMode == .virtualTrackpad && dik == 0x2C)
        )
        .frame(width: 64, height: 64)
    }

    private func triggerManualFrameDump() {
        runner.requestD3DFrameDump()
        dumpPendingFeedback = true
        Task {
            try? await Task.sleep(for: .seconds(1.5))
            dumpPendingFeedback = false
        }
    }

    private func startEmulation() {
        activeLogURL = SessionLogger.shared.startSession(for: exeURL)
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
