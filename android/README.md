# MMM-UI Android

This directory is the dedicated Android subproject for MMM-UI. The installable app lives in `app/`; the macOS and Linux apps remain in their existing directories.

## Goal

The first Android 15 app has a familiar MMM-UI layout and two independent modes:

- **Local Files:** Browse a selected folder tree, queue files and folders, play audio on the device, and keep the local queue and settings between launches.
- **MPD Client:** Connect to an existing MPD server, browse its library, edit its queue, control playback, and remember the five most recently used servers. MPD plays audio through its configured output; the phone acts as a remote control.

Both modes provide search, queue ordering with move buttons, random queue filling, a composer and optional file path, and a configurable title-change banner with a three-second default. The MPD and local queues remain separate. Drag-and-drop ordering is still on the roadmap.

## Implementation

- Kotlin and Jetpack Compose for the Android interface.
- Android Media3 and a media session service for local playback and system media controls.
- The Android folder picker for access to a user-selected music tree.
- A separate MPD client layer using the MPD protocol; no second music database for random queue filling.
- An optional MPD stream player using an HTTP or HTTPS URL saved with each recent MPD server. If no URL is saved, the app checks `http://SERVER:8000/` and `http://SERVER:3689/stream.mp3` and saves the first working audio stream. The music-note button beside the playback controls switches phone audio on or off. It stays disabled when the stream is missing or unreachable. The transport controls continue to control MPD.
- Persistent preferences and the local queue in app storage. MPD passwords remain in memory for the current app session.

Android's system media notification and lock-screen controls carry playback information. A short in-app title banner uses the configured duration; the system may control how long its own notifications remain visible. In MPD mode, hardware media buttons are forwarded to MPD, while the system notification may still control the local stream independently.
The app allows a user-selected plain HTTP stream when needed. The MPD server must be reachable from the phone and have its own HTTP audio output; the app does not proxy or transcode audio.

## Build

In MPD mode, open a folder's overflow menu for **Play Now**, **Queue Next** or **Add to End**. **Audio Outputs** at the bottom of the screen lists the server's output switches and volume sliders where available.

Import this directory into Android Studio with JDK 17 and Android SDK 35. Alternatively, with Gradle 8.13 installed, run `gradle -p android :app:assembleDebug` from the repository root. The APK is written to `android/app/build/outputs/apk/debug/app-debug.apk`. GitHub Actions also builds a debug APK on changes to this directory. The debug APK is for testing; no Play Store signing key or release bundle is included.

Use [PLAN.md](PLAN.md) for runtime verification and remaining desktop parity. Choose a host reachable from the phone; `127.0.0.1` refers to the phone itself. The stream URL may use a different host and port from the MPD command connection.

References: [Android 15 SDK setup](https://developer.android.com/about/versions/15/setup-sdk), [Media3 background playback](https://developer.android.com/media/media3/session/background-playback), [Compose setup](https://developer.android.com/develop/ui/compose/setup-compose-dependencies-and-compiler).
