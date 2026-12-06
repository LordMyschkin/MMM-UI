# Implementation plan

The first installable Android app is implemented. This file remains the checklist for runtime verification and further desktop parity. Queue ordering currently uses move buttons; drag-and-drop and a release-signed App Bundle remain future work.

## 1. Project foundation

- Create a standalone Android Studio/Gradle project under `android/` with an `app` module, application ID, icon, and build instructions.
- Target Android 15 (API 35). Choose and document the lowest supported Android version before the first release.
- Add a small shared domain model for tracks, queue entries, source mode, and settings. Keep the two mode implementations separate.

## 2. Local Files mode

- Let the user select a music folder and retain access to it across launches.
- Browse folders and files, read available tags including composer, and add either a file or a whole folder tree to the queue.
- Implement playback, pause, skip, seek, volume, repeat, consume, random play, queue reordering, and playback persistence.
- Keep playback and media controls working when the app is in the background. Stop local playback when the user explicitly quits the player.

## 3. MPD Client mode

- Connect to a configured MPD host and port and remember the five latest endpoints.
- Browse and search the MPD library, edit and reorder the MPD queue, and provide transport, volume, random, repeat, and consume controls.
- Fill the queue with random tracks from the MPD library up to a configurable target while the client is running.
- Preserve local settings and queue when switching modes. Keep the MPD queue on the server.
- Store an HTTP/HTTPS stream URL with each recent MPD server. Probe the common MPD and OwnTone stream URLs when none is saved. The music-note button in MPD mode switches local stream playback on or off and is disabled until the stream is reachable. Local Files mode remains separate.
- Play the server's HTTP audio output through the Android media service while MPD remains the source of playback state and transport commands. Stop local stream playback on mode switch or disconnection; reconnect after interruptions. Test MP3 over both HTTP and HTTPS and avoid treating the live stream as a seekable file.

## 4. Interface and release

- Adapt the MMM-UI Now Playing panel, queue, browser, search, settings, and mode switcher to a phone layout.
- Provide an optional title-change overlay with a 1–30 second duration and a three-second default.
- Test on an Android 15 device or emulator: both modes, background playback, media buttons, folder access after restart, queue persistence, and mode switching.
- Only then produce a signed APK or App Bundle and document installation and release steps.

## Completion criteria

The Android version is complete when both modes can be used without the desktop apps, the local mode works without MPD, and the behavior above has been verified on Android 15.
