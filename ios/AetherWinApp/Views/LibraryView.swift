import SwiftUI
import UniformTypeIdentifiers

struct GameLibraryEntry: Identifiable, Hashable {
    let id: String
    let name: String
    let exeURL: URL
    let architecture: String
    let modifiedDate: Date
}

struct LibraryView: View {
    @StateObject private var jitDetector = JITDetector()
    @State private var games: [GameLibraryEntry] = []
    @State private var showImporter = false
    @State private var selectedGameForPlay: GameLibraryEntry?
    @State private var selectedGameForMapping: GameLibraryEntry?
    @State private var connectedControllerCount: Int = 0
    @State private var importError: String?

    private var gamesRootURL: URL {
        let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first!
        let dir = docs.appendingPathComponent("Games", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                jitStatusBanner

                if games.isEmpty {
                    ContentUnavailableView {
                        Label("Windows ゲームがありません", systemImage: "folder.badge.plus")
                    } description: {
                        Text("右上の「＋」から .exe またはゲームフォルダをインポートしてください。")
                    } actions: {
                        Button("ファイルをインポート") {
                            showImporter = true
                        }
                        .buttonStyle(.borderedProminent)
                    }
                } else {
                    List {
                        ForEach(games) { game in
                            gameCard(game)
                        }
                        .onDelete(perform: deleteGames)
                    }
                    .listStyle(.insetGrouped)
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
                ToolbarItem(placement: .topBarTrailing) {
                    Button {
                        showImporter = true
                    } label: {
                        Image(systemName: "plus")
                    }
                }
            }
            .fileImporter(
                isPresented: $showImporter,
                allowedContentTypes: [.data, .folder],
                allowsMultipleSelection: true
            ) { result in
                handleImport(result)
            }
            .fullScreenCover(item: $selectedGameForPlay) { game in
                GameScreenView(gameName: game.name, exeURL: game.exeURL)
            }
            .sheet(item: $selectedGameForMapping) { game in
                ControllerMappingView(gameName: game.name, exeURL: game.exeURL)
            }
            .alert("インポートエラー", isPresented: Binding(
                get: { importError != nil },
                set: { if !$0 { importError = nil } }
            )) {
                Button("OK") {}
            } message: {
                Text(importError ?? "")
            }
            .onAppear {
                jitDetector.refresh()
                connectedControllerCount = AetherWinRunner.connectedControllerNames().count
                scanGames()
            }
        }
    }

    private var jitStatusBanner: some View {
        HStack {
            Circle()
                .fill(jitDetector.isJITEnabled ? Color.green : Color.orange)
                .frame(width: 10, height: 10)
            Text(jitDetector.isJITEnabled
                 ? "JIT Active (CS_DEBUGGED)"
                 : "JIT Required（StikDebug / SideJIT で有効化してください）")
                .font(.caption.weight(.medium))
            Spacer()
            Button("再確認") {
                jitDetector.refresh()
                connectedControllerCount = AetherWinRunner.connectedControllerNames().count
            }
            .font(.caption)
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 8)
        .background(jitDetector.isJITEnabled ? Color.green.opacity(0.12) : Color.orange.opacity(0.15))
    }

    private func gameCard(_ game: GameLibraryEntry) -> some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 4) {
                Text(game.name)
                    .font(.headline)
                HStack(spacing: 8) {
                    Text(game.architecture)
                        .font(.caption2.bold())
                        .padding(.horizontal, 6)
                        .padding(.vertical, 2)
                        .background(Color.accentColor.opacity(0.16), in: Capsule())
                    Text(game.modifiedDate, style: .date)
                        .font(.caption2)
                        .foregroundStyle(.secondary)
                }
            }
            Spacer()
            Button {
                selectedGameForMapping = game
            } label: {
                Image(systemName: "slider.horizontal.3")
                    .padding(8)
            }
            .buttonStyle(.borderless)

            Button {
                selectedGameForPlay = game
            } label: {
                Image(systemName: "play.fill")
                    .padding(8)
            }
            .buttonStyle(.borderedProminent)
        }
        .padding(.vertical, 4)
    }

    private func scanGames() {
        let fm = FileManager.default
        guard let subdirs = try? fm.contentsOfDirectory(at: gamesRootURL, includingPropertiesForKeys: [.isDirectoryKey]) else {
            games = []
            return
        }
        var found: [GameLibraryEntry] = []
        for dir in subdirs {
            guard let items = try? fm.contentsOfDirectory(at: dir, includingPropertiesForKeys: [.contentModificationDateKey]) else {
                continue
            }
            for item in items where item.pathExtension.lowercased() == "exe" {
                let arch = AetherWinRunner.detectPEArchitecture(atPath: item.path) ?? "PE"
                let attrs = try? fm.attributesOfItem(atPath: item.path)
                let date = (attrs?[.modificationDate] as? Date) ?? Date()
                found.append(GameLibraryEntry(
                    id: item.path,
                    name: item.deletingPathExtension().lastPathComponent,
                    exeURL: item,
                    architecture: arch,
                    modifiedDate: date
                ))
            }
        }
        games = found.sorted { $0.name.localizedCaseInsensitiveCompare($1.name) == .orderedAscending }
    }

    private func handleImport(_ result: Result<[URL], Error>) {
        switch result {
        case .failure(let err):
            importError = err.localizedDescription
        case .success(let urls):
            let fm = FileManager.default
            for src in urls {
                let scoped = src.startAccessingSecurityScopedResource()
                defer { if scoped { src.stopAccessingSecurityScopedResource() } }
                let folderName = src.deletingPathExtension().lastPathComponent
                let destDir = gamesRootURL.appendingPathComponent(folderName, isDirectory: true)
                do {
                    try fm.createDirectory(at: destDir, withIntermediateDirectories: true)
                    var isDir: ObjCBool = false
                    fm.fileExists(atPath: src.path, isDirectory: &isDir)
                    if isDir.boolValue {
                        if fm.fileExists(atPath: destDir.path) {
                            try fm.removeItem(at: destDir)
                        }
                        try fm.copyItem(at: src, to: destDir)
                    } else {
                        let destFile = destDir.appendingPathComponent(src.lastPathComponent)
                        if fm.fileExists(atPath: destFile.path) {
                            try fm.removeItem(at: destFile)
                        }
                        try fm.copyItem(at: src, to: destFile)
                    }
                } catch {
                    importError = error.localizedDescription
                }
            }
            scanGames()
        }
    }

    private func deleteGames(at offsets: IndexSet) {
        let fm = FileManager.default
        for idx in offsets {
            let dir = games[idx].exeURL.deletingLastPathComponent()
            try? fm.removeItem(at: dir)
        }
        scanGames()
    }
}
