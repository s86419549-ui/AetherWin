import SwiftUI
import UIKit

enum LogFilterCategory: String, CaseIterable, Identifiable {
    case all = "ALL"
    case warnErr = "WARN+ERR"
    case vfs = "VFS"
    case d3d = "D3D"
    case audio = "AUDIO"
    case input = "INPUT"

    var id: String { rawValue }
}

struct LogViewerView: View {
    @Environment(\.dismiss) private var dismiss

    let initialURL: URL?
    let onRequestFrameDump: (() -> Void)?

    @State private var logFiles: [LogFileItem] = []
    @State private var selectedURL: URL?
    @State private var rawText: String = ""
    @State private var filter: LogFilterCategory = .all
    @State private var copiedToast: Bool = false
    @State private var dumpRequestedToast: Bool = false

    init(initialURL: URL? = nil, onRequestFrameDump: (() -> Void)? = nil) {
        self.initialURL = initialURL
        self.onRequestFrameDump = onRequestFrameDump
    }

    private var filteredLines: [String] {
        let lines = rawText.components(separatedBy: .newlines)
        switch filter {
        case .all:
            return lines
        case .warnErr:
            return lines.filter { line in
                line.contains("[WARN]") ||
                line.contains("[ERR]") ||
                line.contains("[CPU FAULT]") ||
                line.contains("[CRASH]") ||
                line.contains("[VFS][MISS]") ||
                line.contains("[HLE][MISS]") ||
                line.contains("[D3D][STUB]") ||
                line.contains("[DIAG]")
            }
        case .vfs:
            return lines.filter { line in
                line.contains("[VFS]") || line.contains("CreateFile") || line.contains("FindFirstFile")
            }
        case .d3d:
            return lines.filter { line in
                line.contains("[D3D]") || line.contains("[D3D8]") || line.contains("[D3D9]")
            }
        case .audio:
            return lines.filter { line in
                line.contains("[AUDIO]")
            }
        case .input:
            return lines.filter { line in
                line.contains("[INPUT]")
            }
        }
    }

    private var activeFileItem: LogFileItem? {
        guard let selectedURL else { return logFiles.first }
        return logFiles.first { $0.url == selectedURL } ?? logFiles.first
    }

    var body: some View {
        NavigationStack {
            VStack(spacing: 10) {
                fileHeaderBar
                CustomSegmentedControl(
                    items: LogFilterCategory.allCases,
                    selection: $filter
                ) { $0.rawValue }
                .padding(.horizontal)

                if rawText.isEmpty {
                    ContentUnavailableView {
                        Label("ログがありません", systemImage: "doc.text")
                    } description: {
                        Text("ゲームを起動すると Documents/Logs/ に診断ログが自動記録されます。")
                    }
                    .frame(maxHeight: .infinity)
                } else if filteredLines.isEmpty {
                    ContentUnavailableView {
                        Label("該当するログ行がありません", systemImage: "line.3.horizontal.decrease.circle")
                    } description: {
                        Text("フィルタ条件「\(filter.rawValue)」に一致する行はありません。")
                    }
                    .frame(maxHeight: .infinity)
                } else {
                    ScrollView {
                        LazyVStack(alignment: .leading, spacing: 3) {
                            ForEach(Array(filteredLines.enumerated()), id: \.offset) { _, line in
                                Text(line)
                                    .font(.system(size: 11, design: .monospaced))
                                    .foregroundStyle(colorForLine(line))
                                    .textSelection(.enabled)
                                    .frame(maxWidth: .infinity, alignment: .leading)
                            }
                        }
                        .padding(10)
                    }
                    .background(Color(.systemGray6).opacity(0.45), in: RoundedRectangle(cornerRadius: 10))
                    .padding(.horizontal)
                }

                actionFooterBar
            }
            .navigationTitle("診断ログ")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    Button("閉じる") { dismiss() }
                }
                ToolbarItem(placement: .topBarTrailing) {
                    Button {
                        reload()
                    } label: {
                        Image(systemName: "arrow.clockwise")
                    }
                }
            }
            .onAppear {
                reload()
            }
        }
    }

    private var fileHeaderBar: some View {
        HStack {
            if logFiles.isEmpty {
                Text("latest.txt (未作成)")
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            } else {
                Menu {
                    ForEach(logFiles) { item in
                        Button {
                            selectedURL = item.url
                            loadSelected()
                        } label: {
                            let kb = max(1, item.sizeBytes / 1024)
                            Text("\(item.name) (\(kb) KB)")
                        }
                    }
                } label: {
                    HStack(spacing: 6) {
                        Image(systemName: "doc.text.fill")
                        Text(activeFileItem?.name ?? "latest.txt")
                            .lineLimit(1)
                            .truncationMode(.middle)
                        Image(systemName: "chevron.down")
                            .font(.caption)
                    }
                    .font(.subheadline.weight(.semibold))
                    .padding(.horizontal, 12)
                    .padding(.vertical, 8)
                    .background(Color(.secondarySystemBackground), in: RoundedRectangle(cornerRadius: 8))
                }
            }

            Spacer()

            if let item = activeFileItem {
                Text(ByteCountFormatter.string(fromByteCount: item.sizeBytes, countStyle: .file))
                    .font(.caption.monospacedDigit())
                    .foregroundStyle(.secondary)
            }
        }
        .padding(.horizontal)
        .padding(.top, 6)
    }

    private var actionFooterBar: some View {
        HStack(spacing: 10) {
            if let onRequestFrameDump {
                Button {
                    onRequestFrameDump()
                    dumpRequestedToast = true
                    Task {
                        try? await Task.sleep(for: .seconds(0.35))
                        reload()
                        try? await Task.sleep(for: .seconds(1.15))
                        dumpRequestedToast = false
                    }
                } label: {
                    Label(dumpRequestedToast ? "記録完了" : "1フレーム詳細ダンプ",
                          systemImage: dumpRequestedToast ? "checkmark.circle.fill" : "camera.viewfinder")
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.bordered)
                .tint(dumpRequestedToast ? .green : .orange)
            }

            Button {
                let textToCopy = (filter == .all) ? rawText : filteredLines.joined(separator: "\n")
                UIPasteboard.general.string = textToCopy
                copiedToast = true
                Task {
                    try? await Task.sleep(for: .seconds(1.5))
                    copiedToast = false
                }
            } label: {
                Label(copiedToast ? "コピー完了" : "全文コピー", systemImage: copiedToast ? "checkmark" : "doc.on.doc")
                    .frame(maxWidth: .infinity)
            }
            .buttonStyle(.bordered)
            .disabled(rawText.isEmpty)

            if let shareURL = activeFileItem?.url {
                ShareLink(item: shareURL) {
                    Label(".txt を共有", systemImage: "square.and.arrow.up")
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent)
            }
        }
        .padding(.horizontal)
        .padding(.bottom, 10)
    }

    private func colorForLine(_ line: String) -> Color {
        if line.contains("[ERR]") || line.contains("[CPU FAULT]") || line.contains("[CRASH]") {
            return .red
        }
        if line.contains("[WARN]") || line.contains("[VFS][MISS]") ||
           line.contains("[HLE][MISS]") || line.contains("[D3D][STUB]") {
            return .orange
        }
        if line.contains("[BOOT]") || line.contains("[D3D") || line.contains("[AUDIO]") || line.contains("[INPUT]") || line.contains("[PERF]") || line.contains("[EXIT]") {
            return .cyan
        }
        return .primary
    }

    private func reload() {
        logFiles = SessionLogger.shared.listLogFiles()
        if selectedURL == nil {
            if let initial = initialURL,
               let match = logFiles.first(where: { $0.url.lastPathComponent == initial.lastPathComponent }) {
                selectedURL = match.url
            } else {
                selectedURL = logFiles.first?.url
            }
        }
        loadSelected()
    }

    private func loadSelected() {
        guard let url = activeFileItem?.url else {
            rawText = ""
            return
        }
        rawText = SessionLogger.shared.readLogText(at: url)
    }
}
