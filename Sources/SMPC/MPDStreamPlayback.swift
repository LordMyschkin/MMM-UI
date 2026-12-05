import AVFoundation
import Foundation

@MainActor final class MPDStreamPlayback {
    private let player = AVPlayer()
    private var currentURL: URL?
    private var retryAfter = Date.distantPast

    func sync(enabled: Bool, state: String, host: String, configuredURL: String) -> String? {
        guard enabled, state == "play" else {
            stop()
            return nil
        }

        let address = configuredURL.trimmingCharacters(in: .whitespacesAndNewlines)
        let components: URLComponents?
        if address.isEmpty {
            var fallback = URLComponents()
            fallback.scheme = "http"
            fallback.host = host
            fallback.port = 8000
            fallback.path = "/"
            components = fallback
        } else {
            components = URLComponents(string: address)
        }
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
