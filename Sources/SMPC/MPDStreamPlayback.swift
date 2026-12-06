import AVFoundation
import Foundation
import Network

private final class StreamProbeResult: @unchecked Sendable {
    private let lock = NSLock()
    private var finished = false
    let connection: NWConnection
    let continuation: CheckedContinuation<Bool, Never>

    init(connection: NWConnection, continuation: CheckedContinuation<Bool, Never>) {
        self.connection = connection
        self.continuation = continuation
    }

    func finish(_ reachable: Bool) {
        lock.lock()
        guard !finished else { lock.unlock(); return }
        finished = true
        lock.unlock()
        connection.cancel()
        continuation.resume(returning: reachable)
    }
}

@MainActor final class MPDStreamPlayback {
    private let player = AVPlayer()
    private var currentURL: URL?
    private var retryAfter = Date.distantPast

    nonisolated static func isReachable(_ address: String) async -> Bool {
        guard let components = URLComponents(string: address),
              let scheme = components.scheme?.lowercased(),
              scheme == "http" || scheme == "https",
              let host = components.host, !host.isEmpty,
              let portNumber = UInt16(exactly: components.port ?? (scheme == "https" ? 443 : 80)),
              let port = NWEndpoint.Port(rawValue: portNumber) else {
            return false
        }
        return await withCheckedContinuation { continuation in
            let queue = DispatchQueue(label: "MMMUI.stream-probe")
            let connection = NWConnection(host: NWEndpoint.Host(host), port: port, using: .tcp)
            let result = StreamProbeResult(connection: connection, continuation: continuation)
            connection.stateUpdateHandler = { state in
                switch state {
                case .ready: result.finish(true)
                case .failed, .cancelled: result.finish(false)
                default: break
                }
            }
            connection.start(queue: queue)
            queue.asyncAfter(deadline: .now() + 3) { result.finish(false) }
        }
    }

    func sync(enabled: Bool, state: String, host: String, configuredURL: String) -> String? {
        guard enabled, state == "play" else {
            stop()
            return nil
        }

        let address = configuredURL.trimmingCharacters(in: .whitespacesAndNewlines)
        let components = URLComponents(string: address)
        guard let components, let scheme = components.scheme?.lowercased(),
              (scheme == "http" || scheme == "https"),
              let streamHost = components.host, !streamHost.isEmpty,
              let url = components.url else {
            stop()
            return "MPD stream: enter a valid HTTP or HTTPS URL in Settings"
        }

        if let item = player.currentItem, item.status == .failed {
            let reason = item.error?.localizedDescription ?? "cannot open audio stream"
            player.replaceCurrentItem(with: nil)
            currentURL = nil
            retryAfter = Date().addingTimeInterval(10)
            return "MPD stream: \(reason)"
        }
        guard Date() >= retryAfter else { return nil }
        if currentURL != url {
            player.replaceCurrentItem(with: AVPlayerItem(url: url))
            currentURL = url
            player.play()
        } else if player.rate == 0 {
            player.play()
        }
        return nil
    }

    func stop() {
        player.pause()
        player.replaceCurrentItem(with: nil)
        currentURL = nil
        retryAfter = .distantPast
    }
}
