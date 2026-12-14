import SwiftUI
import UniformTypeIdentifiers

struct GameExecutableItem: Identifiable, Hashable, Sendable {
    let id: String
    let fileName: String
    let displayName: String
    let url: URL
    let architecture: String
    let modifiedDate: Date
}

struct GameFolderEntry: Identifiable, Hashable, Sendable {
    let id: String
    let folderName: String
    let folderURL: URL
    let executables: [GameExecutableItem]
    let selectedExe: GameExecutableItem
}

private enum LibraryIO {
    static let preferredExePrefix = "aetherwin.preferredExe."

    static var documentsURL: URL {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first!
    }

    static var gamesRootURL: URL {
        let dir = documentsURL.appendingPathComponent("Games", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    static func savedMainExeName(for folderName: String) -> String? {
        UserDefaults.standard.string(forKey: preferredExePrefix + folderName)
    }

    static func saveMainExeName(_ exeFileName: String, for folderName: String) {
        UserDefaults.standard.set(exeFileName, forKey: preferredExePrefix + folderName)
    }

    static func chooseDefaultExe(from items: [GameExecutableItem], folderName: String) -> GameExecutableItem {
        if let saved = savedMainExeName(for: folderName),
           let matched = items.first(where: { $0.fileName.caseInsensitiveCompare(saved) == .orderedSame }) {
            return matched
        }
        let secondaryNames: Set<String> = ["custom.exe", "config.exe", "setup.exe", "uninstall.exe", "unins000.exe"]
        if let primary = items.first(where: { !secondaryNames.contains($0.fileName.lowercased()) }) {
            return primary
        }
        return items[0]
    }

    static func scanAllGames() -> [GameFolderEntry] {
        let fm = FileManager.default
        let gamesDir = gamesRootURL
        let docsDir = documentsURL
        let reservedDocsFolders: Set<String> = ["games", "profiles", "logs", "inbox", "tmp", ".trash"]

        var candidateFolders: [URL] = []

        if let subdirs = try? fm.contentsOfDirectory(
            at: gamesDir,
            includingPropertiesForKeys: [.isDirectoryKey],
            options: [.skipsHiddenFiles]
        ) {
            for url in subdirs {
                var isDir: ObjCBool = false
                if fm.fileExists(atPath: url.path, isDirectory: &isDir), isDir.boolValue {
                    candidateFolders.append(url)
                }
            }
        }

        // Also scan subfolders placed directly under Documents/ (e.g. via Files app)
        if let docItems = try? fm.contentsOfDirectory(
            at: docsDir,
            includingPropertiesForKeys: [.isDirectoryKey],
            options: [.skipsHiddenFiles]
        ) {
            for url in docItems {
                var isDir: ObjCBool = false
                if fm.fileExists(atPath: url.path, isDirectory: &isDir),
                   isDir.boolValue,
                   !reservedDocsFolders.contains(url.lastPathComponent.lowercased()) {
                    candidateFolders.append(url)
                }
            }
        }

        var entries: [GameFolderEntry] = []
        var seenFolderPaths = Set<String>()

        for folder in candidateFolders {
            let stdPath = folder.standardizedFileURL.path
            guard !seenFolderPaths.contains(stdPath) else { continue }
            seenFolderPaths.insert(stdPath)

            guard let items = try? fm.contentsOfDirectory(
                at: folder,
                includingPropertiesForKeys: [.isDirectoryKey, .contentModificationDateKey],
                options: [.skipsHiddenFiles]
            ) else {
                continue
            }

            var exes: [GameExecutableItem] = []
            for item in items where item.pathExtension.lowercased() == "exe" {
                let arch = AetherWinRunner.detectPEArchitecture(atPath: item.path) ?? "PE"
                let attrs = try? fm.attributesOfItem(atPath: item.path)
                let date = (attrs?[.modificationDate] as? Date) ?? Date()
                exes.append(GameExecutableItem(
                    id: item.path,
                    fileName: item.lastPathComponent,
                    displayName: item.deletingPathExtension().lastPathComponent,
                    url: item,
                    architecture: arch,
                    modifiedDate: date
                ))
            }

            guard !exes.isEmpty else { continue }
            exes.sort { $0.fileName.localizedCaseInsensitiveCompare($1.fileName) == .orderedAscending }

            let folderName = folder.lastPathComponent
            let chosen = chooseDefaultExe(from: exes, folderName: folderName)
            entries.append(GameFolderEntry(
                id: stdPath,
                folderName: folderName,
                folderURL: folder,
                executables: exes,
                selectedExe: chosen
            ))
        }

        return entries.sorted { $0.folderName.localizedCaseInsensitiveCompare($1.folderName) == .orderedAscending }
    }

    static func countFilesRecursively(in dir: URL) -> Int {
        let fm = FileManager.default
        guard let items = try? fm.contentsOfDirectory(
            at: dir,
            includingPropertiesForKeys: [.isDirectoryKey],
            options: []
        ) else {
            return 0
        }
        var count = 0
        for item in items {
            var isDir: ObjCBool = false
            fm.fileExists(atPath: item.path, isDirectory: &isDir)
            if isDir.boolValue {
                count += countFilesRecursively(in: item)
            } else {
                count += 1
            }
        }
        return count
    }

    static func copyDirectoryRecursively(
        from srcDir: URL,
        to dstDir: URL,
        copiedCount: inout Int,
        totalCount: Int,
        onProgress: @Sendable (String) -> Void
    ) throws {
        let fm = FileManager.default
        try fm.createDirectory(at: dstDir, withIntermediateDirectories: true)

        let items = try fm.contentsOfDirectory(
            at: srcDir,
            includingPropertiesForKeys: [.isDirectoryKey],
            options: []
        )

        for srcItem in items {
            let dstItem = dstDir.appendingPathComponent(srcItem.lastPathComponent)
            var isDir: ObjCBool = false
            fm.fileExists(atPath: srcItem.path, isDirectory: &isDir)
            if isDir.boolValue {
                try copyDirectoryRecursively(
                    from: srcItem,
                    to: dstItem,
                    copiedCount: &copiedCount,
                    totalCount: totalCount,
                    onProgress: onProgress
                )
            } else {
                copiedCount += 1
                let label = totalCount > 0
                    ? "コピー中 (\(copiedCount)/\(totalCount)): \(srcItem.lastPathComponent)"
                    : "コピー中 (\(copiedCount)): \(srcItem.lastPathComponent)"
                onProgress(label)
                if fm.fileExists(atPath: dstItem.path) {
                    try fm.removeItem(at: dstItem)
                }
                try fm.copyItem(at: srcItem, to: dstItem)
            }
        }
    }
}

struct LibraryView: View {
    @Environment(\.scenePhase) private var scenePhase
    @Environment(\.openURL) private var openURL
    @StateObject private var jitDetector = JITDetector()

    @State private var games: [GameFolderEntry] = []
    @State private var showFolderImporter = false
    @State private var showExeImporter = false
    @State private var isImporting = false
    @State private var importProgressText = "準備中..."

    @State private var selectedLaunch: LaunchTarget?
    @State private var selectedExePickerGame: GameFolderEntry?
    @State private var selectedGameForMapping: GameFolderEntry?
    @State private var showLogViewer = false
    @State private var connectedControllerCount: Int = 0
    @State private var importError: String?

    private struct LaunchTarget: Identifiable {
        let id: String
        let gameName: String
        let exeURL: URL
    }

    var body: some View {
        NavigationStack {
            ZStack {
                VStack(spacing: 0) {
                    jitStatusBanner

                    if games.isEmpty {
                        ContentUnavailableView {
                            Label("Windows ゲームがありません", systemImage: "folder.badge.plus")
                        } description: {
                            Text("右上の「＋」または下のボタンからゲームフォルダや .exe をインポートしてください。\n「ファイル」アプリの「このiPhone内/AetherWin/Games」へ直接配置もできます。")
                        } actions: {
                            VStack(spacing: 10) {
                                Button {
                                    showFolderImporter = true
                                } label: {
                                    Label("ゲームフォルダをインポート", systemImage: "folder.badge.plus")
                                        .frame(minWidth: 220)
                                }
                                .buttonStyle(.borderedProminent)

                                Button {
                                    showExeImporter = true
                                } label: {
                                    Label("単体 .exe をインポート", systemImage: "doc.badge.plus")
                                        .frame(minWidth: 220)
                                }
                                .buttonStyle(.bordered)
                            }
                        }
                    } else {
                        List {
                            ForEach(games) { game in
                                gameCard(game)
                            }
                            .onDelete(perform: deleteGames)
                        }
                        .listStyle(.insetGrouped)
                        .refreshable {
                            await refreshLibrary()
                        }
                    }
                }

                if isImporting {
                    Color.black.opacity(0.45)
                        .ignoresSafeArea()
                    VStack(spacing: 14) {
                        ProgressView()
                            .controlSize(.large)
                        Text("インポート中...")
                            .font(.headline)
                        Text(importProgressText)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                            .multilineTextAlignment(.center)
                            .lineLimit(2)
                    }
                    .padding(24)
                    .frame(maxWidth: 300)
                    .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 16, style: .continuous))
                    .shadow(radius: 12)
                }
            }
            .navigationTitle("AetherWin")
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    HStack(spacing: 4) {
                        Image(systemName: connectedControllerCount > 0 ? "gamecontroller.fill" : "gamecontroller")
                            .foregroundStyle(connectedControllerCount > 0 ? .green : .secondary)
                        if connectedControllerCount > 0 {
                            Text("\(connectedControllerCount)")
                                .font(.caption.bold())
                        }
                    }
                }
                ToolbarItemGroup(placement: .topBarTrailing) {
                    Button {
                        showLogViewer = true
                    } label: {
                        Image(systemName: "doc.text.magnifyingglass")
                    }

                    Button {
                        Task { await refreshLibrary() }
                    } label: {
                        Image(systemName: "arrow.clockwise")
                    }
                    .disabled(isImporting)

                    Menu {
                        Button {
                            showFolderImporter = true
                        } label: {
                            Label("ゲームフォルダをインポート", systemImage: "folder.badge.plus")
                        }
                        Button {
                            showExeImporter = true
                        } label: {
                            Label("単体 .exe をインポート", systemImage: "doc.badge.plus")
                        }
                    } label: {
                        Image(systemName: "plus")
                    }
                    .disabled(isImporting)
                }
            }
            .background {
                // Keep each .fileImporter on a distinct view to avoid SwiftUI presentation conflicts on iOS
                Color.clear
                    .fileImporter(
                        isPresented: $showFolderImporter,
                        allowedContentTypes: [.folder],
                        allowsMultipleSelection: false
                    ) { result in
                        handleFolderImport(result)
                    }
                Color.clear
                    .fileImporter(
                        isPresented: $showExeImporter,
                        allowedContentTypes: [.data, .item],
                        allowsMultipleSelection: false
                    ) { result in
                        handleExeImport(result)
                    }
            }
            .fullScreenCover(item: $selectedLaunch) { target in
                GameScreenView(gameName: target.gameName, exeURL: target.exeURL)
            }
            .sheet(item: $selectedExePickerGame) { game in
                ExecutablePickerSheet(
                    game: game,
                    onLaunch: { chosen in
                        LibraryIO.saveMainExeName(chosen.fileName, for: game.folderName)
                        selectedExePickerGame = nil
                        Task {
                            await refreshLibrary()
                            selectedLaunch = LaunchTarget(
                                id: chosen.url.path,
                                gameName: "\(game.folderName) (\(chosen.fileName))",
                                exeURL: chosen.url
                            )
                        }
                    },
                    onSetDefaultOnly: { chosen in
                        LibraryIO.saveMainExeName(chosen.fileName, for: game.folderName)
                        selectedExePickerGame = nil
                        Task { await refreshLibrary() }
                    }
                )
            }
            .sheet(item: $selectedGameForMapping) { game in
                ControllerMappingView(gameName: game.folderName, exeURL: game.selectedExe.url)
            }
            .sheet(isPresented: $showLogViewer) {
                LogViewerView()
            }
            .alert("インポートエラー", isPresented: Binding(
                get: { importError != nil },
                set: { if !$0 { importError = nil } }
            )) {
                Button("OK") {}
            } message: {
                Text(importError ?? "")
            }
            .task {
                await refreshLibrary()
            }
            .onChange(of: scenePhase) { _, newPhase in
                if newPhase == .active {
                    Task { await refreshLibrary() }
                }
            }
        }
    }

    private var jitStatusBanner: some View {
        let dotColor: Color = jitDetector.isJITPoolPrepared
            ? .green
            : (jitDetector.isJITEnabled ? .yellow : .orange)
        let titleText: String = jitDetector.isJITPoolPrepared
            ? "JIT Active (TXM 32MB 準備完了)"
            : (jitDetector.isJITEnabled
               ? "CS_DEBUGGED 検出済 (TXM プール未確保)"
               : "JIT Required（StikDebug で有効化）")

        return VStack(alignment: .leading, spacing: 4) {
            HStack(spacing: 8) {
                Circle()
                    .fill(dotColor)
                    .frame(width: 10, height: 10)
                VStack(alignment: .leading, spacing: 2) {
                    Text(titleText)
                        .font(.caption.weight(.semibold))
                    if !jitDetector.statusDetail.isEmpty && !jitDetector.isJITPoolPrepared {
                        Text(jitDetector.statusDetail)
                            .font(.caption2)
                            .foregroundStyle(.secondary)
                    }
                }
                Spacer()
                if !jitDetector.isJITPoolPrepared, let url = jitDetector.stikDebugURL {
                    Button("StikDebug") {
                        openURL(url)
                    }
                    .font(.caption.weight(.semibold))
                    .buttonStyle(.borderedProminent)
                    .controlSize(.mini)
                }
                Button("再確認") {
                    jitDetector.refresh()
                    connectedControllerCount = AetherWinRunner.connectedControllerNames().count
                }
                .font(.caption)
                .buttonStyle(.bordered)
                .controlSize(.mini)
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 8)
        .background(dotColor.opacity(0.14))
    }

    private func gameCard(_ game: GameFolderEntry) -> some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 4) {
                Text(game.folderName)
                    .font(.headline)
                HStack(spacing: 6) {
                    Text(game.selectedExe.fileName)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                    Text(game.selectedExe.architecture)
                        .font(.caption2.bold())
                        .padding(.horizontal, 6)
                        .padding(.vertical, 2)
                        .background(Color.accentColor.opacity(0.16), in: Capsule())
                    if game.executables.count > 1 {
                        Text("他 \(game.executables.count - 1) 個の .exe")
                            .font(.caption2)
                            .padding(.horizontal, 6)
                            .padding(.vertical, 2)
                            .background(Color.secondary.opacity(0.16), in: Capsule())
                    }
                }
                Text(game.selectedExe.modifiedDate, style: .date)
                    .font(.caption2)
                    .foregroundStyle(.tertiary)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .contentShape(Rectangle())
            .onTapGesture {
                if game.executables.count > 1 {
                    selectedExePickerGame = game
                } else {
                    launchGame(game)
                }
            }

            Button {
                selectedGameForMapping = game
            } label: {
                Image(systemName: "slider.horizontal.3")
                    .padding(8)
            }
            .buttonStyle(.borderless)

            Button {
                launchGame(game)
            } label: {
                Image(systemName: "play.fill")
                    .padding(8)
            }
            .buttonStyle(.borderedProminent)
        }
        .padding(.vertical, 4)
    }

    private func launchGame(_ game: GameFolderEntry) {
        selectedLaunch = LaunchTarget(
            id: game.selectedExe.url.path,
            gameName: game.folderName,
            exeURL: game.selectedExe.url
        )
    }

    @MainActor
    private func refreshLibrary() async {
        jitDetector.refresh()
        connectedControllerCount = AetherWinRunner.connectedControllerNames().count
        let scanned = await Task.detached(priority: .userInitiated) {
            LibraryIO.scanAllGames()
        }.value
        games = scanned
    }

    private func handleFolderImport(_ result: Result<[URL], Error>) {
        switch result {
        case .failure(let err):
            importError = err.localizedDescription
        case .success(let urls):
            guard let srcFolder = urls.first else { return }
            isImporting = true
            importProgressText = "\(srcFolder.lastPathComponent) を準備中..."

            Task.detached(priority: .userInitiated) {
                let scoped = srcFolder.startAccessingSecurityScopedResource()
                defer {
                    if scoped { srcFolder.stopAccessingSecurityScopedResource() }
                }

                do {
                    let fm = FileManager.default
                    var isDir: ObjCBool = false
                    guard fm.fileExists(atPath: srcFolder.path, isDirectory: &isDir), isDir.boolValue else {
                        throw NSError(
                            domain: "com.aetherwin.import",
                            code: 1,
                            userInfo: [NSLocalizedDescriptionKey: "選択された項目はフォルダではありません。"]
                        )
                    }

                    let destDir = LibraryIO.gamesRootURL.appendingPathComponent(srcFolder.lastPathComponent, isDirectory: true)
                    if srcFolder.standardizedFileURL == destDir.standardizedFileURL {
                        await refreshLibrary()
                        await MainActor.run {
                            isImporting = false
                            importProgressText = ""
                        }
                        return
                    }

                    let totalFiles = LibraryIO.countFilesRecursively(in: srcFolder)
                    var copiedCount = 0

                    if fm.fileExists(atPath: destDir.path) {
                        await MainActor.run {
                            importProgressText = "既存フォルダを更新中..."
                        }
                        try fm.removeItem(at: destDir)
                    }

                    try LibraryIO.copyDirectoryRecursively(
                        from: srcFolder,
                        to: destDir,
                        copiedCount: &copiedCount,
                        totalCount: totalFiles
                    ) { status in
                        Task { @MainActor in
                            importProgressText = status
                        }
                    }

                    await refreshLibrary()
                    await MainActor.run {
                        isImporting = false
                        importProgressText = ""
                    }
                } catch {
                    await MainActor.run {
                        isImporting = false
                        importProgressText = ""
                        importError = error.localizedDescription
                    }
                }
            }
        }
    }

    private func handleExeImport(_ result: Result<[URL], Error>) {
        switch result {
        case .failure(let err):
            importError = err.localizedDescription
        case .success(let urls):
            guard let srcFile = urls.first else { return }
            guard srcFile.pathExtension.lowercased() == "exe" else {
                importError = "選択されたファイル「\(srcFile.lastPathComponent)」は .exe ではありません。フォルダ全体を読み込む場合は「ゲームフォルダをインポート」を使用してください。"
                return
            }

            isImporting = true
            importProgressText = "コピー中: \(srcFile.lastPathComponent)"

            Task.detached(priority: .userInitiated) {
                let scoped = srcFile.startAccessingSecurityScopedResource()
                defer {
                    if scoped { srcFile.stopAccessingSecurityScopedResource() }
                }

                do {
                    let fm = FileManager.default
                    let folderName = srcFile.deletingPathExtension().lastPathComponent
                    let destDir = LibraryIO.gamesRootURL.appendingPathComponent(folderName, isDirectory: true)
                    try fm.createDirectory(at: destDir, withIntermediateDirectories: true)
                    let destFile = destDir.appendingPathComponent(srcFile.lastPathComponent)
                    if fm.fileExists(atPath: destFile.path) {
                        try fm.removeItem(at: destFile)
                    }
                    try fm.copyItem(at: srcFile, to: destFile)
                    LibraryIO.saveMainExeName(srcFile.lastPathComponent, for: folderName)

                    await refreshLibrary()
                    await MainActor.run {
                        isImporting = false
                        importProgressText = ""
                    }
                } catch {
                    await MainActor.run {
                        isImporting = false
                        importProgressText = ""
                        importError = error.localizedDescription
                    }
                }
            }
        }
    }

    private func deleteGames(at offsets: IndexSet) {
        let fm = FileManager.default
        for idx in offsets {
            try? fm.removeItem(at: games[idx].folderURL)
        }
        Task { await refreshLibrary() }
    }
}

private struct ExecutablePickerSheet: View {
    let game: GameFolderEntry
    let onLaunch: (GameExecutableItem) -> Void
    let onSetDefaultOnly: (GameExecutableItem) -> Void
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                Section("起動する実行ファイルを選択 (\(game.folderName))") {
                    ForEach(game.executables) { exe in
                        HStack {
                            Button {
                                onLaunch(exe)
                            } label: {
                                HStack {
                                    VStack(alignment: .leading, spacing: 3) {
                                        HStack(spacing: 6) {
                                            Text(exe.fileName)
                                                .font(.headline)
                                                .foregroundStyle(.primary)
                                            if exe.id == game.selectedExe.id {
                                                Text("メイン")
                                                    .font(.caption2.bold())
                                                    .padding(.horizontal, 6)
                                                    .padding(.vertical, 2)
                                                    .background(Color.green.opacity(0.2), in: Capsule())
                                                    .foregroundStyle(.green)
                                            }
                                        }
                                        Text(exe.architecture)
                                            .font(.caption)
                                            .foregroundStyle(.secondary)
                                    }
                                    Spacer()
                                    Image(systemName: "play.circle.fill")
                                        .font(.title3)
                                        .foregroundStyle(Color.accentColor)
                                }
                                .contentShape(Rectangle())
                            }
                            .buttonStyle(.plain)
                        }
                        .swipeActions(edge: .trailing) {
                            Button("メインに設定") {
                                onSetDefaultOnly(exe)
                            }
                            .tint(.green)
                        }
                    }
                }
            }
            .navigationTitle("実行ファイル選択")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("閉じる") { dismiss() }
                }
            }
        }
        .presentationDetents([.medium, .large])
    }
}
