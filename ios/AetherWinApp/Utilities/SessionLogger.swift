import Foundation

struct LogFileItem: Identifiable, Hashable {
    let url: URL
    let name: String
    let modifiedAt: Date
    let sizeBytes: Int64

    var id: URL { url }

    var isLatest: Bool {
        name == "latest.txt" || name == "latest.log"
    }
}

@MainActor
final class SessionLogger {
    static let shared = SessionLogger()

    private let maxRetainedSessions = 20

    private init() {}

    var logsDirectory: URL {
        let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
        let dir = docs.appendingPathComponent("Logs", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    var latestLogURL: URL {
        logsDirectory.appendingPathComponent("latest.txt")
    }

    private(set) var currentSessionLogURL: URL?

    func installCrashHandlers() {
        _ = logsDirectory
        AetherWinRunner.installCrashHandlers(withLatestLogPath: latestLogURL.path)
    }

    @discardableResult
    func startSession(for exeURL: URL) -> URL {
        let dir = logsDirectory
        let rawName = exeURL.deletingPathExtension().lastPathComponent
        let sanitized = rawName.map { ch -> Character in
            if ch.isLetter || ch.isNumber || ch == "-" || ch == "_" {
                return ch
            }
            return "_"
        }
        let baseName = sanitized.isEmpty ? "AetherWin" : String(sanitized)

        let fmt = DateFormatter()
        fmt.locale = Locale(identifier: "en_US_POSIX")
        fmt.dateFormat = "yyyyMMdd_HHmmss"
        let stamp = fmt.string(from: Date())

        let sessionURL = dir.appendingPathComponent("\(baseName)_\(stamp).txt")
        let iso = ISO8601DateFormatter().string(from: Date())
        let header = "# AetherWin Session Log\n# Exe: \(exeURL.lastPathComponent)\n# Started: \(iso)\n"
        if let data = header.data(using: .utf8) {
            try? data.write(to: sessionURL, options: .atomic)
            try? data.write(to: latestLogURL, options: .atomic)
        }

        currentSessionLogURL = sessionURL
        rotateOldLogs(keeping: maxRetainedSessions)
        AetherWinRunner.setActiveSessionLogPath(sessionURL.path, latestLogPath: latestLogURL.path)
        return sessionURL
    }

    func endSession() {
        AetherWinRunner.setActiveSessionLogPath(nil, latestLogPath: latestLogURL.path)
    }

    func appendLine(_ line: String) {
        AetherWinRunner.appendLogLine(toActiveFiles: line)
    }

    func listLogFiles() -> [LogFileItem] {
        let dir = logsDirectory
        guard let urls = try? FileManager.default.contentsOfDirectory(
            at: dir,
            includingPropertiesForKeys: [.contentModificationDateKey, .fileSizeKey],
            options: [.skipsHiddenFiles]
        ) else {
            return []
        }

        var items: [LogFileItem] = []
        for url in urls where url.pathExtension.lowercased() == "txt" || url.pathExtension.lowercased() == "log" {
            let rv = try? url.resourceValues(forKeys: [.contentModificationDateKey, .fileSizeKey])
            let mdate = rv?.contentModificationDate ?? Date.distantPast
            let sz = Int64(rv?.fileSize ?? 0)
            items.append(LogFileItem(url: url, name: url.lastPathComponent, modifiedAt: mdate, sizeBytes: sz))
        }

        items.sort { a, b in
            if a.isLatest != b.isLatest { return a.isLatest }
            return a.modifiedAt > b.modifiedAt
        }
        return items
    }

    func readLogText(at url: URL) -> String {
        guard let data = try? Data(contentsOf: url) else {
            return ""
        }
        return String(decoding: data, as: UTF8.self)
    }

    private func rotateOldLogs(keeping limit: Int) {
        let sessions = listLogFiles().filter { !$0.isLatest }
        guard sessions.count > limit else { return }
        let fm = FileManager.default
        for item in sessions.dropFirst(limit) {
            try? fm.removeItem(at: item.url)
        }
    }
}
