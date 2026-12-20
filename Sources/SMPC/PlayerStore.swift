import Foundation
import Combine
import MediaPlayer
import AppKit

enum Page: String, CaseIterable {
    case queue = "Queue", library = "Library", search = "Search"
}

enum MPDFolderAction {
    case playNow, next, append
}

@MainActor final class PlayerStore: ObservableObject {
    static let shared = PlayerStore()

    @Published var page: Page = .queue
    @Published var settings = Settings.load()
    @Published var password = ""
    @Published var status = MPDStatus([:])
    @Published var currentSong: Song?
    @Published var queue: [Song] = []
    @Published var entries: [LibraryEntry] = []
    @Published var browserPath = ""
    @Published var searchText = ""
    @Published var searchResults: [Song] = []
    @Published var connectionText = "Connecting…"
    @Published var message = "Ready"
    @Published var showAbout = false
    @Published var showSettings = false
    @Published var menuBarMode = false
    @Published var statistics: MPDStatistics?
    @Published var isFilling = false
    @Published private(set) var isAddingMPDFolder = false
    @Published private(set) var isReplacingWithAlbum = false
    @Published var streamReachable = false
    @Published var seekDraft = 0.0
    @Published var volumeDraft = 0.0
    @Published var seeking = false
    @Published var adjustingVolume = false
    @Published var dropTargetID: Int?

    private var worker: Task<Void, Never>?
    private var fileImport: Task<Void, Never>?
    private var lastSongID = Int.min
    private var lastQueueVersion = Int.min
    private var recent: [String] = []
    private let mpdStream = MPDStreamPlayback()
    private var streamProbeKey = ""
    private var lastStreamProbe = Date.distantPast
    private var streamDiscoveryKey = ""
    private var lastStreamDiscovery = Date.distantPast
    private lazy var local: LocalBackend = {
        let backend = LocalBackend()
        backend.store = self
        return backend
    }()
    var isLocal: Bool { settings.source == .local }
    var localLibraryCount: Int { local.library.count }
    func rescanLocalLibrary() { local.scanLibrary() }

    private init() {
        settings.port = min(65535, max(1, settings.port))
        settings.localFillTarget = min(500, max(1, settings.localFillTarget))
        settings.mpdFillTarget = min(500, max(1, settings.mpdFillTarget))
    }

    private func client() -> MPDClient {
        MPDClient(host: settings.host, port: settings.port, password: password)
    }

    var outputClient: MPDClient? { isLocal ? nil : client() }

    func start() {
        guard worker == nil else { return }
        MediaControls.shared.install()
        if isLocal { local.activate() }
        worker = Task {
            var cycle = 0
            while !Task.isCancelled {
                if isLocal {
                    if settings.autoFill && queue.count < settings.fillTarget {
                        await fill(to: settings.fillTarget, autoStart: true)
                    }
                    try? await Task.sleep(for: .seconds(10))
                } else {
                    await refresh()
                    if settings.autoFill && cycle % 3 == 0 { await fill(to: settings.fillTarget, autoStart: true) }
                    cycle += 1
                    try? await Task.sleep(for: .seconds(3))
                }
            }
        }
        if !isLocal { Task { await browse("") } }
    }

    func stop() {
        worker?.cancel()
        worker = nil
        fileImport?.cancel()
        if isLocal { persistLocalQueue() }
        local.deactivate()
        mpdStream.stop()
        TrackIsland.shared.hide()
        MediaControls.shared.clear()
    }

    func refresh() async {
        if isLocal {
            let text = "Local Files · \(settings.musicFolder.isEmpty ? "choose folder" : (settings.musicFolder as NSString).lastPathComponent)"
            if connectionText != text { connectionText = text }
            return
        }
        let mpd = client()
        do {
            let fresh = try await mpd.status()
            guard isCurrent(mpd) else { return }
            status = fresh
            connectionText = "MPD Client · \(settings.host):\(settings.port)"
            probeStreamAvailability()
            if let streamError = mpdStream.sync(enabled: settings.mpdStreamEnabled && streamReachable,
                                                state: fresh.state, host: settings.host,
                                                configuredURL: settings.mpdStreamURL) {
                message = streamError
                streamReachable = false
            }
            if fresh.songID != lastSongID {
                let wasConnected = lastSongID != Int.min
                let song = try await mpd.currentSong()
                guard isCurrent(mpd) else { return }
                currentSong = song
                lastSongID = fresh.songID
                if wasConnected, settings.showTrackIsland, let currentSong {
                    TrackIsland.shared.show(song: currentSong, duration: settings.trackIslandDuration)
                }
            }
            if fresh.queueVersion != lastQueueVersion {
                let latestQueue = try await mpd.queue()
                guard isCurrent(mpd) else { return }
                queue = latestQueue
                lastQueueVersion = fresh.queueVersion
            }
            MediaControls.shared.update(song: currentSong, status: fresh)
        } catch {
            guard isCurrent(mpd) else { return }
            connectionText = "MPD Client · Disconnected"
            message = error.localizedDescription
            mpdStream.stop()
            streamReachable = false
            MediaControls.shared.clearInfo()
        }
    }

    private func isCurrent(_ mpd: MPDClient) -> Bool {
        !isLocal && settings.host == mpd.host && settings.port == mpd.port && password == mpd.password
    }

    func perform(_ command: String, success: String) {
        if isLocal {
            if executeLocal(command) { message = success }
            return
        }
        if command == "next" || command == "previous" || command.hasPrefix("playid ") ||
            command.hasPrefix("seekid ") {
            mpdStream.stop()
        }
        Task {
            do {
                _ = try await client().request(command)
                message = success
                await refresh()
            } catch { message = error.localizedDescription }
        }
    }

    private func executeLocal(_ command: String) -> Bool {
        let parts = command.split(separator: " ")
        guard let verb = parts.first else { return false }
        let number = parts.count > 1 ? Int(parts[1]) : nil
        switch verb {
        case "play": if status.state != "play" { local.playPause() }
        case "playid": if let number { local.play(number) }
        case "pause": local.pause(number == 1)
        case "stop": local.stop()
        case "next": local.next()
        case "previous": local.previous()
        case "seekid": if parts.count > 2, let seconds = Double(parts[2]) { local.seek(seconds) }
        case "setvol": if let number { local.setVolume(number) }
        case "random": settings.localRandom = number == 1; status.random = settings.localRandom; saveSettings()
        case "repeat": settings.localRepeat = number == 1; status.repeatQueue = settings.localRepeat; saveSettings()
        case "consume": settings.localConsume = number == 1; status.consume = settings.localConsume; saveSettings()
        case "deleteid": if let number { local.remove(number) }
        case "moveid": if parts.count > 2, let number, let position = Int(parts[2]) { local.move(number, to: position) }
        case "clear": local.clear()
        case "update": local.scanLibrary()
        default: return false
        }
        return true
    }

    func selectLocalFiles() {
        if settings.musicFolder.isEmpty { chooseMusicFolder(); return }
        fileImport?.cancel()
        switchToLocal()
    }

    @discardableResult
    func playMP3Files(_ urls: [URL]) -> Bool {
        let files = urls.filter { $0.isFileURL && $0.pathExtension.lowercased() == "mp3" }
        guard !files.isEmpty else { return false }
        fileImport?.cancel()
        start()
        fileImport = Task {
            let songs = await LocalBackend.readMP3Files(files)
            guard !Task.isCancelled else { return }
            fileImport = nil
            guard !songs.isEmpty else {
                message = "No playable MP3 files in the selection."
                return
            }
            if !isLocal { switchToLocal() }
            local.prependAndPlay(songs)
            page = .queue
        }
        return true
    }

    func chooseMusicFolder() {
        let panel = NSOpenPanel()
        panel.message = "Choose the root of your local music library"
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.allowsMultipleSelection = false
        if !settings.musicFolder.isEmpty { panel.directoryURL = URL(fileURLWithPath: settings.musicFolder) }
        guard panel.runModal() == .OK, let url = panel.url else { return }
        fileImport?.cancel()
        settings.musicFolder = url.path
        switchToLocal()
    }

    private func switchToLocal() {
        mpdStream.stop()
        streamReachable = false
        settings.source = .local
        do { try settings.save() } catch { message = error.localizedDescription }
        local.activate()
        page = .queue
    }

    func selectMPDClient() {
        guard isLocal else { return }
        useMPDInstance(MPDInstance(host: settings.host, port: settings.port, streamURL: settings.mpdStreamURL))
    }

    func useMPDInstance(_ instance: MPDInstance) {
        fileImport?.cancel()
        if isLocal {
            persistLocalQueue()
            local.deactivate()
        }
        settings.rememberMPD()
        mpdStream.stop()
        if settings.host != instance.host || settings.port != instance.port { password = "" }
        settings.host = instance.host
        settings.port = instance.port
        settings.mpdStreamURL = settings.recentMPD.first(where: { $0.id == instance.id })?.streamURL ?? instance.streamURL
        settings.source = .mpd
        streamReachable = false
        status = MPDStatus([:])
        queue = []
        currentSong = nil
        entries = []
        searchResults = []
        browserPath = ""
        page = .queue
        connectionText = "Connecting…"
        settings.rememberMPD()
        do { try settings.save() } catch { message = error.localizedDescription }
        lastSongID = Int.min
        lastQueueVersion = Int.min
        probeStreamAvailability(force: true)
        Task { await refresh(); await browse("") }
    }

    func toggleLocalStream() {
        guard !isLocal, streamReachable else { return }
        settings.mpdStreamEnabled.toggle()
        if settings.mpdStreamEnabled {
            if let error = mpdStream.sync(enabled: true, state: status.state,
                                          host: settings.host, configuredURL: settings.mpdStreamURL) {
                message = error
            }
        } else { mpdStream.stop() }
        do { try settings.save() } catch { message = error.localizedDescription }
    }

    private func probeStreamAvailability(force: Bool = false) {
        let address = settings.mpdStreamURL.trimmingCharacters(in: .whitespacesAndNewlines)
        let key = "\(settings.host):\(settings.port)|\(address)"
        guard !isLocal else { streamReachable = false; mpdStream.stop(); return }
        guard !address.isEmpty else {
            streamReachable = false; mpdStream.stop(); discoverStream(); return
        }
        if !force && key == streamProbeKey && Date().timeIntervalSince(lastStreamProbe) < 15 { return }
        if key != streamProbeKey { streamReachable = false }
        streamProbeKey = key
        lastStreamProbe = Date()
        Task {
            let reachable = await MPDStreamPlayback.isReachable(address)
            guard !isLocal, key == streamProbeKey else { return }
            streamReachable = reachable
            if reachable && settings.mpdStreamEnabled &&
                connectionText == "MPD Client · \(settings.host):\(settings.port)" {
                if let error = mpdStream.sync(enabled: true, state: status.state,
                                              host: settings.host, configuredURL: address) {
                    message = error
                }
            } else { mpdStream.stop() }
        }
    }

    private func discoverStream() {
        let endpoint = "\(settings.host):\(settings.port)"
        if endpoint == streamDiscoveryKey && Date().timeIntervalSince(lastStreamDiscovery) < 60 { return }
        streamDiscoveryKey = endpoint
        lastStreamDiscovery = Date()
        var mpdURL = URLComponents()
        mpdURL.scheme = "http"; mpdURL.host = settings.host; mpdURL.port = 8000; mpdURL.path = "/"
        var ownToneURL = URLComponents()
        ownToneURL.scheme = "http"; ownToneURL.host = settings.host
        ownToneURL.port = 3689; ownToneURL.path = "/stream.mp3"
        let candidates = [mpdURL.url?.absoluteString, ownToneURL.url?.absoluteString].compactMap { $0 }
        Task {
            for candidate in candidates {
                guard !isLocal, settings.mpdStreamURL.isEmpty,
                      endpoint == "\(settings.host):\(settings.port)" else { return }
                if await MPDStreamPlayback.isAudioStreamAvailable(candidate) {
                    guard !isLocal, settings.mpdStreamURL.isEmpty,
                          endpoint == "\(settings.host):\(settings.port)" else { return }
                    settings.mpdStreamURL = candidate
                    settings.rememberMPD()
                    do { try settings.save() } catch { message = error.localizedDescription }
                    message = "Found stream: \(candidate)"
                    probeStreamAvailability(force: true)
                    return
                }
            }
        }
    }

    func moveToMenuBar() {
        guard !menuBarMode else { return }
        let window = NSApp.windows.first { $0.title == "MMM-UI" }
        showSettings = false
        showAbout = false
        menuBarMode = true
        MenuBarController.shared.show(window: window)
        DispatchQueue.main.async {
            window?.orderOut(nil)
            NSApp.hide(nil)
        }
    }

    func playPause() {
        let command = status.state == "play" ? "pause 1" : status.state == "pause" ? "pause 0" : "play"
        perform(command, success: "Playback updated")
    }
    func playID(_ id: Int) { perform("playid \(id)", success: "Playing selected track") }
    func previous() { perform("previous", success: "Previous track") }
    func next() { perform("next", success: "Next track") }
    func stopPlayback() { perform("stop", success: "Stopped") }
    func seek(_ seconds: Double) {
        guard status.songID >= 0 else { return }
        perform("seekid \(status.songID) \(max(0, Int(seconds)))", success: "Position updated")
    }
    func volume(_ value: Double) { perform("setvol \(min(100, max(0, Int(value))))", success: "Volume updated") }
    func setRandom(_ value: Bool) { perform("random \(value ? 1 : 0)", success: "Random updated") }
    func setRepeat(_ value: Bool) { perform("repeat \(value ? 1 : 0)", success: "Repeat updated") }
    func setConsume(_ value: Bool) { perform("consume \(value ? 1 : 0)", success: "Consume updated") }
    func remove(_ song: Song) { perform("deleteid \(song.id)", success: "Removed \(song.displayTitle)") }

    func clearQueue() {
        settings.autoFill = false
        saveSettings()
        perform("clear", success: "Queue cleared; shuffle switched off")
    }

    func move(_ sourceID: Int, to targetID: Int, after: Bool) {
        guard let source = queue.firstIndex(where: { $0.id == sourceID }),
              let target = queue.firstIndex(where: { $0.id == targetID }), source != target else { return }
        let insertion = target + (after ? 1 : 0)
        let destination = insertion > source ? insertion - 1 : insertion
        guard destination != source else { return }
        perform("moveid \(sourceID) \(destination)", success: "Queue reordered")
    }

    func saveSettings() {
        mpdStream.stop()
        settings.port = min(65535, max(1, settings.port))
        settings.fillTarget = min(500, max(1, settings.fillTarget))
        if settings.host.trimmingCharacters(in: .whitespaces).isEmpty { settings.host = "127.0.0.1" }
        if !isLocal { settings.rememberMPD() }
        do { try settings.save(); message = "Settings saved" }
        catch { message = error.localizedDescription }
        if isLocal {
            local.browse(browserPath)
        } else {
            probeStreamAvailability(force: true)
            lastQueueVersion = Int.min
            lastSongID = Int.min
            Task { await refresh(); await browse(browserPath) }
        }
    }

    func persistLocalQueue() {
        settings.localQueue = queue
        do { try settings.save() }
        catch { message = error.localizedDescription }
    }

    func browse(_ path: String) async {
        if isLocal { local.browse(path); return }
        do {
            let mpd = client()
            let result = try await mpd.browse(path)
            guard isCurrent(mpd) else { return }
            entries = result
            browserPath = path
        } catch { message = error.localizedDescription }
    }
    func browseBack() {
        let parent = (browserPath as NSString).deletingLastPathComponent
        let destination = isLocal && parent == settings.musicFolder ? "" : parent
        Task { await browse(destination == "." ? "" : destination) }
    }

    func loadPlaylist(_ name: String) { perform("load \(MPDClient.quote(name))", success: "Playlist added") }
    func add(_ song: Song) {
        if isLocal { _ = local.add(song); message = "Added \(song.displayTitle)" }
        else { perform("addid \(MPDClient.quote(song.file))", success: "Added \(song.displayTitle)") }
    }
    func addFolder(_ path: String, afterCurrent: Bool = false) {
        guard isLocal else { return }
        local.addFolder(path, afterCurrent: afterCurrent)
    }

    func playWholeAlbum(_ song: Song) {
        guard !isReplacingWithAlbum else { return }
        isReplacingWithAlbum = true
        let localMode = isLocal
        let mpd = client()
        message = "Reading album…"
        Task {
            defer { isReplacingWithAlbum = false }
            if localMode {
                let tracks = await local.albumTracks(for: song)
                guard isLocal, queue.contains(where: { $0.id == song.id && $0.file == song.file }) else { return }
                guard !tracks.isEmpty else { message = "No album tracks found."; return }
                local.replaceWithAlbum(tracks, replacing: song.id)
                return
            }
            var inserted: [Int] = []
            var startedPlayback = false
            do {
                let tracks = try await mpd.albumTracks(for: song)
                guard isCurrent(mpd) else { return }
                guard !tracks.isEmpty else { message = "No album tracks found."; return }
                let latest = try await mpd.queue()
                guard isCurrent(mpd), let index = latest.firstIndex(where: { $0.id == song.id && $0.file == song.file }) else {
                    return
                }
                for (offset, track) in tracks.enumerated() {
                    guard isCurrent(mpd) else {
                        throw MPDError(message: "MPD source changed.")
                    }
                    inserted += try await mpd.enqueueTracks([track.file][...], at: index + 1 + offset)
                    guard inserted.count == offset + 1 else {
                        throw MPDError(message: "MPD returned no queue ID.")
                    }
                }
                guard isCurrent(mpd), let firstID = inserted.first else {
                    throw MPDError(message: "MPD source changed.")
                }
                mpdStream.stop()
                _ = try await mpd.request("playid \(firstID)")
                startedPlayback = true
                if try await mpd.queue().contains(where: { $0.id == song.id }) {
                    _ = try await mpd.request("deleteid \(song.id)")
                }
                guard isCurrent(mpd) else { return }
                await refresh()
                message = "Playing album · \(tracks.count) tracks"
            } catch {
                if !startedPlayback {
                    for id in inserted { _ = try? await mpd.request("deleteid \(id)") }
                }
                guard isCurrent(mpd) else { return }
                await refresh()
                message = "Whole Album: \(error.localizedDescription)"
            }
        }
    }

    func addMPDFolder(_ path: String, action: MPDFolderAction) {
        guard !isLocal, !path.isEmpty, !isAddingMPDFolder else { return }
        let mpd = client()
        isAddingMPDFolder = true
        message = "Reading folder…"
        Task {
            defer { isAddingMPDFolder = false }
            var addingTracks = false
            do {
                let files = try await mpd.folderTracks(path)
                guard isCurrent(mpd) else { return }
                guard !files.isEmpty else {
                    message = "This folder contains no playable tracks."
                    return
                }
                var insertionPosition: Int?
                if action != .append {
                    let latest = try await mpd.status()
                    if latest.songPosition >= 0 { insertionPosition = latest.songPosition + 1 }
                }
                var firstID: Int?
                let batchSize = 64
                for start in stride(from: 0, to: files.count, by: batchSize) {
                    guard isCurrent(mpd) else { return }
                    addingTracks = true
                    let end = min(start + batchSize, files.count)
                    let ids = try await mpd.enqueueTracks(files[start..<end], at: insertionPosition.map { $0 + start })
                    if start == 0 { firstID = ids.first }
                }
                guard isCurrent(mpd) else { return }
                if action == .playNow {
                    guard let firstID else { throw MPDError(message: "MPD did not return a queue ID for the first track.") }
                    mpdStream.stop()
                    _ = try await mpd.request("playid \(firstID)")
                }
                guard isCurrent(mpd) else { return }
                await refresh()
                guard isCurrent(mpd) else { return }
                message = "Added \(files.count.formatted()) tracks from \((path as NSString).lastPathComponent)"
            } catch {
                guard isCurrent(mpd) else { return }
                if addingTracks { await refresh() }
                guard isCurrent(mpd) else { return }
                message = addingTracks
                    ? "The folder may have been partly queued. \(error.localizedDescription)"
                    : error.localizedDescription
            }
        }
    }
    func addNext(_ song: Song) {
        if isLocal { _ = local.add(song, afterCurrent: true); message = "Queued next: \(song.displayTitle)"; return }
        Task {
            do {
                let mpd = client()
                let latest = try await mpd.status()
                let position = latest.songPosition >= 0 ? " \(latest.songPosition + 1)" : ""
                _ = try await mpd.request("addid \(MPDClient.quote(song.file))\(position)")
                message = "Queued next: \(song.displayTitle)"
                await refresh()
            } catch { message = error.localizedDescription }
        }
    }
    func addAndPlay(_ song: Song) {
        if isLocal { local.play(local.add(song)); return }
        Task {
            do {
                let mpd = client()
                let fields = MPDClient.fields(try await mpd.request("addid \(MPDClient.quote(song.file))"))
                guard let id = Int(fields["id"] ?? "") else { throw MPDError(message: "MPD returned no queue ID.") }
                _ = try await mpd.request("playid \(id)")
                message = "Playing \(song.displayTitle)"
                await refresh()
            } catch { message = error.localizedDescription }
        }
    }

    func search() {
        if isLocal {
            searchResults = local.search(searchText)
            message = "\(searchResults.count) search results"
            return
        }
        Task {
            do {
                searchResults = try await client().search(searchText)
                message = "\(searchResults.count) search results"
            } catch { message = error.localizedDescription }
        }
    }

    func fill(to target: Int, autoStart: Bool = false) async {
        guard !isFilling else { return }
        isFilling = true
        defer { isFilling = false }
        if isLocal { local.fill(to: target, autoStart: autoStart); return }
        let mpd = client()
        do {
            guard try await mpd.status().queueLength < target, isCurrent(mpd) else { return }
            let files = try await mpd.folderTracks()
            guard isCurrent(mpd), !Task.isCancelled else { return }
            guard !files.isEmpty else { throw MPDError(message: "MPD library is empty. Update it in Settings.") }
            let initial = try await mpd.status()
            let missing = max(0, target - initial.queueLength)
            guard missing > 0, isCurrent(mpd) else { return }
            var queued = Set(try await mpd.queue().map(\.file))
            queued.formUnion(recent)
            var selection: [String] = []
            for _ in 0..<missing {
                var chosen = files[Int.random(in: files.indices)]
                for _ in 0..<30 {
                    if !queued.contains(chosen) { break }
                    chosen = files[Int.random(in: files.indices)]
                }
                queued.insert(chosen)
                selection.append(chosen)
            }
            let batchSize = 64
            for start in stride(from: 0, to: selection.count, by: batchSize) {
                guard isCurrent(mpd), !Task.isCancelled else { return }
                let batch = selection[start..<min(start + batchSize, selection.count)]
                _ = try await mpd.enqueueTracks(batch, at: nil)
                guard isCurrent(mpd), !Task.isCancelled else { return }
                recent.append(contentsOf: batch)
                recent = Array(recent.suffix(50))
            }
            if autoStart && initial.state == "stop" && initial.queueLength == 0 {
                _ = try await mpd.request("play")
            }
            guard isCurrent(mpd) else { return }
            message = "Added \(selection.count) random track\(selection.count == 1 ? "" : "s")"
            await refresh()
        } catch {
            if isCurrent(mpd) { message = "Auto fill: \(error.localizedDescription)" }
        }
    }

    func showAboutDialog() {
        showAbout = true
        if isLocal { statistics = local.statistics(); return }
        Task {
            do { statistics = try await client().statistics() }
            catch { message = error.localizedDescription }
        }
    }

    func pauseBeforeExit() async {
        if isLocal { local.pause(true); return }
        do {
            if try await client().status().state == "play" {
                _ = try await client().request("pause 1")
            }
        } catch { message = error.localizedDescription }
    }
}
