import AppKit
import Combine
import SwiftUI
import UniformTypeIdentifiers

private enum Palette {
    static let background = Color(hex: 0x10151D)
    static let panel = Color(hex: 0x1A222E)
    static let now = Color(hex: 0x233347)
    static let row = Color(hex: 0x212C3A)
    static let border = Color(hex: 0x303B49)
    static let text = Color(hex: 0xEEF2F5)
    static let muted = Color(hex: 0x99A8B6)
    static let accent = Color(hex: 0xB8F36B)
}

private extension Color {
    init(hex: UInt32) {
        self.init(.sRGB, red: Double((hex >> 16) & 0xff) / 255,
                  green: Double((hex >> 8) & 0xff) / 255,
                  blue: Double(hex & 0xff) / 255, opacity: 1)
    }
}

private struct Panel<Content: View>: View {
    let content: Content
    init(@ViewBuilder content: () -> Content) { self.content = content() }
    var body: some View {
        content
            .background(Palette.panel, in: RoundedRectangle(cornerRadius: 12))
            .overlay(RoundedRectangle(cornerRadius: 12).stroke(Palette.border, lineWidth: 1))
    }
}

private struct ActionButton: View {
    let title: String
    var accent = false
    var action: () -> Void
    var body: some View {
        Button(action: action) { Text(title).font(.system(size: 11, weight: .medium)) }
            .buttonStyle(.plain)
            .padding(.horizontal, 9).padding(.vertical, 5)
            .foregroundStyle(accent ? Color(hex: 0x172316) : Palette.text)
            .background(accent ? Palette.accent : Color(hex: 0x263443), in: RoundedRectangle(cornerRadius: 7))
            .overlay(RoundedRectangle(cornerRadius: 7).stroke(accent ? Palette.accent : Color(hex: 0x3A4A59)))
    }
}

private final class FirstMouseNSButton: NSButton {
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
}

private struct FirstMousePlayerButton: NSViewRepresentable {
    let symbol: String
    let accent: Bool
    let enabled: Bool
    let help: String
    let action: () -> Void

    final class Coordinator: NSObject {
        var action: () -> Void
        init(action: @escaping () -> Void) { self.action = action }
        @objc func click() { action() }
    }

    func makeCoordinator() -> Coordinator { Coordinator(action: action) }

    func makeNSView(context: Context) -> FirstMouseNSButton {
        let button = FirstMouseNSButton()
        button.isBordered = false
        button.imagePosition = .imageOnly
        button.imageScaling = .scaleProportionallyDown
        button.focusRingType = .none
        button.target = context.coordinator
        button.action = #selector(Coordinator.click)
        button.wantsLayer = true
        button.layer?.cornerRadius = 9
        button.layer?.borderWidth = 1
        return button
    }

    func updateNSView(_ button: FirstMouseNSButton, context: Context) {
        context.coordinator.action = action
        button.isEnabled = enabled
        button.image = NSImage(systemSymbolName: symbol, accessibilityDescription: help)?
            .withSymbolConfiguration(.init(pointSize: 16, weight: .bold))
        button.contentTintColor = !enabled
            ? NSColor(srgbRed: 105 / 255, green: 118 / 255, blue: 128 / 255, alpha: 1)
            : accent
            ? NSColor(srgbRed: 23 / 255, green: 35 / 255, blue: 22 / 255, alpha: 1)
            : NSColor(srgbRed: 238 / 255, green: 242 / 255, blue: 245 / 255, alpha: 1)
        button.layer?.backgroundColor = accent && enabled
            ? NSColor(srgbRed: 184 / 255, green: 243 / 255, blue: 107 / 255, alpha: 1).cgColor
            : NSColor(srgbRed: 38 / 255, green: 52 / 255, blue: 67 / 255, alpha: 1).cgColor
        button.layer?.borderColor = accent && enabled
            ? NSColor(srgbRed: 184 / 255, green: 243 / 255, blue: 107 / 255, alpha: 1).cgColor
            : NSColor(srgbRed: 58 / 255, green: 74 / 255, blue: 89 / 255, alpha: 1).cgColor
        button.toolTip = help
        button.setAccessibilityLabel(help)
    }
}

struct MainView: View {
    @StateObject private var store = PlayerStore.shared

    var body: some View {
        VStack(spacing: 8) {
            header
            nowPlaying
            HStack(spacing: 8) {
                Panel { mainPanel.padding(.horizontal, 9).padding(.vertical, 6) }
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                Panel { sidebar.padding(12) }
                    .frame(width: 230)
                    .frame(maxHeight: .infinity, alignment: .top)
            }
            Text(store.message)
                .font(.system(size: 11))
                .foregroundStyle(Palette.muted)
                .lineLimit(1)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(.horizontal, 14).padding(.top, 9).padding(.bottom, 8)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(Palette.background)
        .foregroundStyle(Palette.text)
        .preferredColorScheme(.dark)
        .onDrop(of: [.fileURL], isTargeted: nil, perform: loadDroppedFiles)
        .onAppear { store.start(); store.seekDraft = store.status.elapsed; store.volumeDraft = Double(max(0, store.status.volume)) }
        .onChange(of: store.status.elapsed) { _, value in if !store.seeking { store.seekDraft = value } }
        .onChange(of: store.status.volume) { _, value in if !store.adjustingVolume { store.volumeDraft = Double(max(0, value)) } }
        .sheet(isPresented: $store.showAbout) { AboutView(store: store) }
        .sheet(isPresented: $store.showSettings) { settingsPopup }
    }

    private func loadDroppedFiles(_ providers: [NSItemProvider]) -> Bool {
        guard !providers.isEmpty else { return false }
        let group = DispatchGroup()
        var files = [URL?](repeating: nil, count: providers.count)
        for (index, provider) in providers.enumerated() {
            group.enter()
            provider.loadItem(forTypeIdentifier: UTType.fileURL.identifier, options: nil) { item, _ in
                let url = (item as? URL)
                    ?? (item as? Data).flatMap { URL(dataRepresentation: $0, relativeTo: nil) }
                DispatchQueue.main.async {
                    files[index] = url
                    group.leave()
                }
            }
        }
        group.notify(queue: .main) {
            store.playMP3Files(files.compactMap { $0 })
        }
        return true
    }

    private var header: some View {
        HStack(spacing: 11) {
            ZStack {
                RoundedRectangle(cornerRadius: 9).fill(Palette.accent).frame(width: 31, height: 31)
                Image(systemName: "play.fill").font(.system(size: 15)).foregroundStyle(Color(hex: 0x172316))
            }
            VStack(alignment: .leading, spacing: 0) {
                Text("MMM-UI").font(.system(size: 19, weight: .bold))
                Text(store.isLocal ? "Local music player + library shuffle" : "MPD desktop player + library shuffle")
                    .font(.system(size: 10)).foregroundStyle(Palette.muted)
            }
            Spacer()
            ActionButton(title: "ⓘ") { store.showAboutDialog() }
            Menu {
                Button("Local Files…") { store.selectLocalFiles() }
                Button("MPD Client") { store.selectMPDClient() }
                ForEach(store.settings.recentMPD.prefix(5)) { instance in
                    Button("MPD · \(instance.label)") { store.useMPDInstance(instance) }
                }
                Divider()
                Button("Choose Music Folder…") { store.chooseMusicFolder() }
            } label: {
                HStack(spacing: 6) {
                    Text(store.connectionText).lineLimit(1)
                    Image(systemName: "chevron.down").font(.system(size: 9, weight: .bold))
                }
                .font(.system(size: 11)).foregroundStyle(Palette.accent)
                .padding(.horizontal, 11).padding(.vertical, 7)
                .background(Color(hex: 0x202D39), in: RoundedRectangle(cornerRadius: 9))
            }
            .menuStyle(.borderlessButton)
            .fixedSize()
            .help("Switch playback source")
        }
    }

    private var nowPlaying: some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text("●  NOW PLAYING").font(.system(size: 11, weight: .bold)).foregroundStyle(Palette.accent)
                Spacer()
                if store.status.bitrate > 0 && store.status.state != "stop" {
                    Text("\(store.status.bitrate) kbit/s")
                        .font(.system(size: 10)).foregroundStyle(Palette.accent)
                        .padding(.horizontal, 8).padding(.vertical, 4)
                        .background(Color(hex: 0x334A3E), in: RoundedRectangle(cornerRadius: 7))
                }
            }
            HStack(spacing: 12) {
                VStack(alignment: .leading, spacing: 1) {
                    Text(store.currentSong?.displayTitle ?? "No track selected")
                        .font(.system(size: 21, weight: .bold)).lineLimit(1)
                    Text(subtitle).font(.system(size: 13)).foregroundStyle(Color(hex: 0xC1CED6)).lineLimit(1)
                    if let composer = store.currentSong?.composer, !composer.isEmpty {
                        Text("Composed by \(composer)").font(.system(size: 11)).foregroundStyle(Palette.accent).lineLimit(1)
                    }
                    if store.settings.showFilePath, let file = store.currentSong?.file {
                        Text(file).font(.system(size: 10)).foregroundStyle(Palette.muted).lineLimit(1)
                    }
                }
                Spacer(minLength: 8)
                HStack(spacing: 6) {
                    playerButton("backward.end.fill", help: "Previous track") { store.previous() }
                    playerButton("stop.fill", help: "Stop") { store.stopPlayback() }
                    playerButton(store.status.state == "play" ? "pause.fill" : "play.fill", accent: true,
                                 help: "Play or pause") { store.playPause() }
                    playerButton("forward.end.fill", help: "Next track") { store.next() }
                    if !store.isLocal {
                        playerButton("music.note", accent: store.settings.mpdStreamEnabled,
                                     enabled: store.streamReachable,
                                     help: store.streamReachable
                                        ? (store.settings.mpdStreamEnabled ? "Stop audio on this Mac" : "Play audio on this Mac")
                                        : "Configure a reachable stream URL in Settings") {
                            store.toggleLocalStream()
                        }
                    }
                }
            }
            HStack(spacing: 8) {
                Text(clock(store.seeking ? store.seekDraft : store.status.elapsed)).frame(width: 34, alignment: .leading)
                Slider(value: $store.seekDraft, in: 0...max(1, store.status.duration)) { editing in
                    store.seeking = editing
                    if !editing { store.seek(store.seekDraft) }
                }
                .tint(Palette.accent)
                .frame(height: 24)
                Text(clock(store.status.duration)).frame(width: 34, alignment: .trailing)
            }
            .font(.system(size: 10)).foregroundStyle(Palette.muted)
        }
        .padding(.horizontal, 14).padding(.top, 7).padding(.bottom, 2)
        .background(Palette.now, in: RoundedRectangle(cornerRadius: 12))
        .overlay(RoundedRectangle(cornerRadius: 12).stroke(Color(hex: 0x3D5146), lineWidth: 1))
    }

    private var subtitle: String {
        guard let song = store.currentSong else { return "Choose music from Queue, Library or Search" }
        return [song.artist, song.album].filter { !$0.isEmpty }.joined(separator: "  ·  ")
    }

    private func playerButton(_ symbol: String, accent: Bool = false, enabled: Bool = true, help: String,
                              action: @escaping () -> Void) -> some View {
        FirstMousePlayerButton(symbol: symbol, accent: accent, enabled: enabled, help: help, action: action)
            .frame(width: accent ? 41 : 37, height: accent ? 37 : 35)
    }

    @ViewBuilder private var mainPanel: some View {
        switch store.page {
        case .queue: queuePage
        case .library: libraryPage
        case .search: searchPage
        }
    }

    private var settingsPopup: some View {
        VStack(spacing: 12) {
            HStack {
                Text("Settings · \(store.settings.source.rawValue)")
                    .font(.system(size: 19, weight: .bold))
                Spacer()
                ActionButton(title: "Close") { store.showSettings = false }
            }
            settingsPage
        }
        .padding(20)
        .frame(width: 680, height: 540)
        .background(Palette.background)
        .foregroundStyle(Palette.text)
        .preferredColorScheme(.dark)
    }

    private var queuePage: some View {
        VStack(spacing: 5) {
            HStack {
                Text("Queue · \(store.queue.count) tracks").font(.system(size: 17, weight: .bold))
                Spacer()
                ActionButton(title: "Clear queue") { store.clearQueue() }
            }
            ScrollView {
                LazyVStack(spacing: 2) {
                    ForEach(store.queue, id: \.id) { song in QueueRow(song: song, store: store) }
                }
            }
        }
    }

    private var libraryPage: some View {
        VStack(spacing: 5) {
            HStack {
                if !store.browserPath.isEmpty { ActionButton(title: "← Back") { store.browseBack() } }
                Text(store.browserPath.isEmpty
                     ? (store.isLocal ? (store.settings.musicFolder as NSString).lastPathComponent : "Library")
                     : store.browserPath)
                    .font(.system(size: 16, weight: .bold)).lineLimit(1)
                Spacer()
                if store.isLocal {
                    ActionButton(title: "Add folder") {
                        store.addFolder(store.browserPath.isEmpty ? store.settings.musicFolder : store.browserPath)
                    }
                } else if !store.browserPath.isEmpty {
                    Menu("Queue Folder") { mpdFolderActions(store.browserPath) }
                        .fixedSize()
                        .disabled(store.isAddingMPDFolder)
                }
                ActionButton(title: "Refresh") { Task { await store.browse(store.browserPath) } }
            }
            ScrollView {
                LazyVStack(spacing: 3) {
                    ForEach(store.entries.filter { $0.kind == "directory" }, id: \.path) { entry in
                        HStack {
                            HStack {
                                Image(systemName: "folder.fill").foregroundStyle(Palette.accent)
                                Text(entry.name).lineLimit(1)
                                Spacer()
                            }
                            .contentShape(Rectangle())
                            .onTapGesture { Task { await store.browse(entry.path) } }
                            if store.isLocal {
                                ActionButton(title: "Next") { store.addFolder(entry.path, afterCurrent: true) }
                                ActionButton(title: "Add") { store.addFolder(entry.path) }
                            }
                        }
                        .frame(maxWidth: .infinity).padding(7)
                        .background(Palette.row, in: RoundedRectangle(cornerRadius: 7))
                        .contextMenu {
                            if !store.isLocal { mpdFolderActions(entry.path) }
                        }
                    }
                    ForEach(store.entries.filter { $0.kind == "playlist" }, id: \.path) { entry in
                        HStack {
                            Image(systemName: "music.note.list").foregroundStyle(Palette.accent)
                            Text(entry.name).lineLimit(1)
                            Spacer()
                            ActionButton(title: "Load") { store.loadPlaylist(entry.path) }
                        }
                        .padding(5).background(Palette.row, in: RoundedRectangle(cornerRadius: 7))
                    }
                    ForEach(store.entries.compactMap(\.song), id: \.file) { song in
                        SongResultRow(song: song, store: store, showPlay: false)
                    }
                }
            }
        }
    }

    @ViewBuilder private func mpdFolderActions(_ path: String) -> some View {
        Button("Play Now") { store.addMPDFolder(path, action: .playNow) }
            .disabled(store.isAddingMPDFolder)
        Button("Queue Next") { store.addMPDFolder(path, action: .next) }
            .disabled(store.isAddingMPDFolder)
        Button("Add to End") { store.addMPDFolder(path, action: .append) }
            .disabled(store.isAddingMPDFolder)
    }

    private var searchPage: some View {
        VStack(spacing: 7) {
            HStack {
                TextField("Search title, artist, album…", text: $store.searchText)
                    .textFieldStyle(.roundedBorder)
                    .onSubmit { store.search() }
                ActionButton(title: "Search", accent: true) { store.search() }
            }
            Text("\(store.searchResults.count) results · Next queues behind the current track")
                .font(.system(size: 11)).foregroundStyle(Palette.muted)
                .frame(maxWidth: .infinity, alignment: .leading)
            ScrollView {
                LazyVStack(spacing: 3) {
                    ForEach(store.searchResults, id: \.file) { song in
                        SongResultRow(song: song, store: store, showPlay: true)
                    }
                }
            }
        }
    }

    private var settingsPage: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                if store.isLocal {
                    Text("Local music folder").font(.system(size: 18, weight: .bold))
                    Text(store.settings.musicFolder).foregroundStyle(Palette.muted).textSelection(.enabled)
                    HStack {
                        ActionButton(title: "Choose folder…") { store.chooseMusicFolder() }
                        ActionButton(title: "Rescan library") { store.rescanLocalLibrary() }
                    }
                } else {
                    Text("Connection").font(.system(size: 18, weight: .bold))
                    Picker("Recent MPD servers", selection: Binding<String>(
                        get: {
                            let current = MPDInstance(host: store.settings.host, port: store.settings.port).id
                            return store.settings.recentMPD.contains { $0.id == current } ? current : ""
                        },
                        set: { id in
                            if let instance = store.settings.recentMPD.first(where: { $0.id == id }) {
                                store.useMPDInstance(instance)
                            }
                        }
                    )) {
                        Text("Custom connection").tag("")
                        ForEach(store.settings.recentMPD) { instance in
                            Text(instance.label).tag(instance.id)
                        }
                    }
                    .pickerStyle(.menu)
                    HStack {
                        VStack(alignment: .leading) {
                            Text("MPD host").foregroundStyle(Palette.muted)
                            TextField("127.0.0.1", text: $store.settings.host)
                        }
                        VStack(alignment: .leading) {
                            Text("Port").foregroundStyle(Palette.muted)
                            TextField("6600", value: $store.settings.port, format: .number)
                                .frame(width: 75)
                        }
                    }
                    Text("MPD password (kept only for this session)").foregroundStyle(Palette.muted)
                    SecureField("Password", text: $store.password)
                    Text("Audio on this Mac").font(.system(size: 18, weight: .bold)).padding(.top, 5)
                    TextField("Stream URL for this MPD server", text: $store.settings.mpdStreamURL)
                    Text("Leave the URL empty to check MPD :8000 and OwnTone :3689/stream.mp3. The note button becomes available when an audio stream is reachable.")
                        .foregroundStyle(Palette.muted)
                }
                Text("Library shuffle").font(.system(size: 18, weight: .bold)).padding(.top, 5)
                Toggle("Fill queue with random library tracks", isOn: $store.settings.autoFill)
                HStack {
                    Text("Keep at least")
                    TextField("20", value: $store.settings.fillTarget, format: .number).frame(width: 60)
                    Text("tracks in the queue (1–500)")
                }
                Text("The app keeps filling while it runs. If the queue is empty, playback starts automatically.")
                    .foregroundStyle(Palette.muted)
                Text("Display").font(.system(size: 18, weight: .bold)).padding(.top, 5)
                Toggle("Show file path below composer", isOn: $store.settings.showFilePath)
                Toggle("Show track changes by the camera", isOn: $store.settings.showTrackIsland)
                Stepper("Title display duration: \(store.settings.trackIslandDuration) seconds",
                        value: $store.settings.trackIslandDuration, in: 1...30)
                    .disabled(!store.settings.showTrackIsland)
                if !store.isLocal {
                    Text("On exit").font(.system(size: 18, weight: .bold)).padding(.top, 5)
                    Toggle("Ask whether to pause MPD before quitting", isOn: $store.settings.askPauseOnExit)
                    Text("Closing MMM-UI stops automatic queue filling. MPD keeps playing unless you choose to pause it.")
                        .foregroundStyle(Palette.muted)
                }
                HStack {
                    ActionButton(title: store.isLocal ? "Save settings" : "Save and connect", accent: true) {
                        store.saveSettings()
                    }
                    if !store.isLocal {
                        ActionButton(title: "Update MPD database") { store.perform("update", success: "Database update started") }
                        ActionButton(title: "Check MPD library") {
                            Task {
                                do { store.message = "MPD library: \(try await MPDClient(host: store.settings.host, port: store.settings.port, password: store.password).libraryCount()) tracks" }
                                catch { store.message = error.localizedDescription }
                            }
                        }
                    }
                }
            }
            .font(.system(size: 12))
            .frame(maxWidth: 610, alignment: .leading)
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }

    private var sidebar: some View {
        VStack(alignment: .leading, spacing: 9) {
            Text("PLAYBACK").font(.system(size: 11, weight: .bold)).foregroundStyle(Palette.accent)
            HStack {
                Text("Volume")
                Spacer()
                Text(store.status.volume < 0 ? "Unavailable" : "\(store.status.volume)%")
                    .foregroundStyle(Palette.muted)
            }
            Slider(value: $store.volumeDraft, in: 0...100) { editing in
                store.adjustingVolume = editing
                if !editing { store.volume(store.volumeDraft) }
            }.tint(Palette.accent)
            Toggle(store.isLocal ? "Random playback" : "MPD random", isOn: Binding(get: { store.status.random }, set: { store.setRandom($0) }))
            Toggle("Repeat queue", isOn: Binding(get: { store.status.repeatQueue }, set: { store.setRepeat($0) }))
            Toggle("Consume played tracks", isOn: Binding(get: { store.status.consume }, set: { store.setConsume($0) }))
            Divider().overlay(Palette.border).padding(.vertical, 4)
            Text("LIBRARY SHUFFLE").font(.system(size: 11, weight: .bold)).foregroundStyle(Palette.accent)
            Text(store.settings.autoFill ? "On · keep \(store.settings.fillTarget) tracks in the queue" : "Off · enable in Settings")
                .font(.system(size: 11)).foregroundStyle(Palette.muted)
            ActionButton(title: store.isFilling ? "Filling…" : "Fill to 200 random tracks") {
                Task { await store.fill(to: 200) }
            }
            .disabled(store.isFilling)
            Spacer(minLength: 0)
            if let client = store.outputClient {
                MPDOutputMenu(client: client).id(client)
            }
        }
        .font(.system(size: 12))
        .toggleStyle(.checkbox)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
    }
}

@MainActor private final class MPDOutputPresentation: ObservableObject {
    @Published var isOpen = false
    @Published var outputs: [MPDOutput] = []
    @Published var drafts: [UInt32: Int] = [:]
    @Published var busy = true
    @Published var error: String?
}

private struct MPDOutputMenu: View {
    let client: MPDClient
    @StateObject private var presentation = MPDOutputPresentation()

    var body: some View {
        Button {
            presentation.isOpen.toggle()
        } label: {
            HStack {
                Label("Audio Outputs", systemImage: "speaker.wave.2")
                Spacer()
                Image(systemName: "chevron.down").font(.caption)
            }
        }
        .popover(isPresented: $presentation.isOpen, arrowEdge: .bottom) {
            MPDOutputControls(client: client, presentation: presentation)
        }
    }
}

private struct MPDOutputControls: View {
    let client: MPDClient
    @ObservedObject var presentation: MPDOutputPresentation

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("Audio Outputs").font(.headline)
                Spacer()
                Button {
                    update()
                } label: {
                    Image(systemName: "arrow.clockwise")
                }
                .accessibilityLabel("Refresh audio outputs")
                .disabled(presentation.busy)
            }
            if let error = presentation.error {
                Text(error).font(.caption).foregroundStyle(.secondary)
            }
            if presentation.outputs.isEmpty, presentation.error == nil {
                Text(presentation.busy ? "Loading outputs…" : "No audio outputs reported.").foregroundStyle(.secondary)
            }
            if !presentation.outputs.isEmpty {
                ScrollView {
                    VStack(alignment: .leading, spacing: 10) {
                        ForEach(presentation.outputs) { output in
                            VStack(alignment: .leading, spacing: 5) {
                                Toggle(output.name, isOn: Binding(
                                    get: { output.enabled },
                                    set: { update("\($0 ? "enableoutput" : "disableoutput") \(output.id)") }
                                ))
                                if let volumeCommand = output.volumeCommand {
                                    volumeSlider(for: output, command: volumeCommand)
                                }
                            }
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
                .frame(height: min(300, CGFloat(presentation.outputs.reduce(0) { $0 + ($1.volumeCommand == nil ? 30 : 60) })))
                .disabled(presentation.busy)
            }
            if !presentation.outputs.isEmpty, !presentation.outputs.contains(where: { $0.volumeCommand != nil }) {
                Text("Per-output volume is unavailable on this server.").font(.caption).foregroundStyle(.secondary)
            }
        }
        .padding(14)
        .frame(width: 320)
        .task { await loadOutputs() }
    }

    private func volumeSlider(for output: MPDOutput, command: String) -> some View {
        let currentValue = presentation.drafts[output.id] ?? output.volume
        return HStack {
            Slider(value: Binding(
                get: { Double(presentation.drafts[output.id] ?? output.volume ?? 50) },
                set: { presentation.drafts[output.id] = Int($0.rounded()) }
            ), in: 0...100, step: 1) {
                Text("Volume for \(output.name)")
            } onEditingChanged: { editing in
                if !editing, let value = presentation.drafts[output.id], value != output.volume {
                    update("\(command) \(value)")
                }
            }
            .labelsHidden()
            .tint(Palette.accent)
            Text(currentValue.map { "\($0)%" } ?? "—")
                .monospacedDigit()
                .frame(width: 42, alignment: .trailing)
                .help(currentValue == nil ? "The current volume is unavailable." : "Output volume")
        }
    }

    private func update(_ command: String? = nil) {
        guard !presentation.busy else { return }
        presentation.busy = true
        Task { await loadOutputs(command) }
    }

    private func loadOutputs(_ command: String? = nil) async {
        presentation.busy = true
        defer {
            presentation.drafts = [:]
            presentation.busy = false
        }
        presentation.error = nil
        do {
            if let command { _ = try await client.request(command) }
            let latest = try await client.outputs()
            guard !Task.isCancelled else { return }
            presentation.outputs = latest
        } catch {
            guard !Task.isCancelled else { return }
            presentation.error = error.localizedDescription
        }
    }
}

private struct QueueRow: View {
    let song: Song
    @ObservedObject var store: PlayerStore

    var body: some View {
        HStack(spacing: 6) {
            HStack(spacing: 6) {
                HStack(spacing: 5) {
                    Image(systemName: "line.3.horizontal").foregroundStyle(Palette.accent)
                    Text("\(song.position + 1)").foregroundStyle(Palette.muted)
                }.frame(width: 50, alignment: .leading)
                VStack(alignment: .leading, spacing: 0) {
                    Text(song.displayTitle).font(.system(size: 13, weight: .semibold)).lineLimit(1)
                    Text(song.displayArtist).font(.system(size: 10)).foregroundStyle(Palette.muted).lineLimit(1)
                }
                Spacer(minLength: 4)
                Text(song.durationText).font(.system(size: 10)).foregroundStyle(Palette.muted)
            }
            .contentShape(Rectangle())
            .onTapGesture(count: 2) { store.playID(song.id) }
            ActionButton(title: "Play") { store.playID(song.id) }
            ActionButton(title: "×") { store.remove(song) }
        }
        .padding(.horizontal, 8).padding(.vertical, 3)
        .frame(height: 35)
        .background(store.status.songID == song.id ? Color(hex: 0x2D3A3A) : Palette.row,
                    in: RoundedRectangle(cornerRadius: 7))
        .overlay(RoundedRectangle(cornerRadius: 7)
            .stroke(store.dropTargetID == song.id ? Palette.accent : Color.clear, lineWidth: 2))
        .contextMenu {
            Button("Whole Album") { store.playWholeAlbum(song) }
                .disabled(store.isReplacingWithAlbum)
        }
        .draggable(String(song.id))
        .dropDestination(for: String.self) { dragged, location in
            guard let text = dragged.first, let source = Int(text) else { return false }
            store.move(source, to: song.id, after: location.y > 17)
            return true
        } isTargeted: { store.dropTargetID = $0 ? song.id : nil }
    }
}

private struct SongResultRow: View {
    let song: Song
    @ObservedObject var store: PlayerStore
    var showPlay: Bool
    var body: some View {
        HStack(spacing: 5) {
            VStack(alignment: .leading, spacing: 0) {
                Text(song.displayTitle).font(.system(size: 12, weight: .semibold)).lineLimit(1)
                Text([song.artist, song.album].filter { !$0.isEmpty }.joined(separator: " · "))
                    .font(.system(size: 10)).foregroundStyle(Palette.muted).lineLimit(1)
            }
            Spacer(minLength: 8)
            ActionButton(title: "Next", accent: showPlay) { store.addNext(song) }
            ActionButton(title: "Add") { store.add(song) }
            if showPlay { ActionButton(title: "Play") { store.addAndPlay(song) } }
        }
        .padding(6)
        .background(Palette.row, in: RoundedRectangle(cornerRadius: 7))
    }
}

private struct AboutView: View {
    @ObservedObject var store: PlayerStore
    @Environment(\.dismiss) private var dismiss

    private var versionLabel: String {
        guard let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String else {
            return "Development build"
        }
        return "Version \(version)"
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack {
                Image(systemName: "play.square.fill").font(.system(size: 38)).foregroundStyle(Palette.accent)
                VStack(alignment: .leading) {
                    Text("MMM-UI · Martins MacOS Music UI").font(.system(size: 23, weight: .bold))
                    Text(versionLabel).foregroundStyle(Palette.accent)
                }
            }
            Text("A native macOS app built with Swift and SwiftUI, with macOS media key support. Inspired by A-mpd, ympd and ashuffle, and developed with OpenAI Codex.")
                .foregroundStyle(Palette.muted)
                .fixedSize(horizontal: false, vertical: true)
            VStack(alignment: .leading, spacing: 9) {
                feature("Local music", icon: "folder", description: "Play and browse music in a folder and its subfolders.")
                feature("MPD and OwnTone", icon: "server.rack", description: "Control playback and the queue, switch between recent servers, or listen to their streams on this Mac.")
                feature("Audio outputs", icon: "speaker.wave.2", description: "Enable and disable individual outputs. Read and adjust their volume on supported servers.")
                feature("Infinite shuffle", icon: "shuffle", description: "Keep the queue topped up to your chosen size with random tracks from the active library.")
            }
            .padding(12)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Palette.row, in: RoundedRectangle(cornerRadius: 9))
            VStack(alignment: .leading, spacing: 3) {
                Text(store.isLocal ? "LOCAL LIBRARY" : "MPD STATISTICS")
                    .font(.system(size: 11, weight: .bold)).foregroundStyle(Palette.accent)
                if let stats = store.statistics {
                    Text("Artists: \(stats.artists.formatted())   Albums: \(stats.albums.formatted())   Songs: \(stats.songs.formatted())")
                    if store.isLocal {
                        Text("Total duration: \(clock(Double(stats.databasePlaytime)))")
                    } else {
                        Text("Play time: \(clock(Double(stats.playtime)))   Uptime: \(clock(Double(stats.uptime)))")
                        Text("Database play time: \(clock(Double(stats.databasePlaytime)))")
                        if let updated = stats.updated { Text("Database updated: \(updated.formatted())") }
                    }
                } else { Text("Loading…") }
            }
            .font(.system(size: 11)).padding(12)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Palette.panel, in: RoundedRectangle(cornerRadius: 9))
            HStack { Spacer(); ActionButton(title: "Close", accent: true) { dismiss() } }
        }
        .padding(24)
        .frame(width: 560)
        .background(Palette.background)
        .foregroundStyle(Palette.text)
        .preferredColorScheme(.dark)
    }

    private func feature(_ title: String, icon: String, description: String) -> some View {
        HStack(alignment: .top, spacing: 9) {
            Image(systemName: icon)
                .foregroundStyle(Palette.accent)
                .frame(width: 20)
                .accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 2) {
                Text(title).fontWeight(.semibold)
                Text(description).foregroundStyle(Palette.muted)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .font(.system(size: 12))
    }
}
