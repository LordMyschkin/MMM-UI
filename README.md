# MMM-UI · Martins MacOS Music UI

A native SwiftUI macOS music player inspired by A-mpd. The first macOS app menu lets you switch between **Local Files** and **MPD Client**. Both modes provide a compact Now Playing panel, queue, library browser, search, settings, and random queue filling.

The native Qt version for Arch Linux is in [linux/](linux/README.md).
The [standalone Windows x64 app](windows-standalone/README.md) uses Win32 and Windows Media Foundation.
The Android 15 version is a separate [android/ subproject](android/README.md) with its own app module and APK build.

Prebuilt Windows x64, Android and Arch Linux packages are attached to the [tagged releases](https://github.com/LordMyschkin/MMM-UI/releases). In all four apps, MPD library folders can be played immediately, queued next or appended. Audio output switches and per-output volume are available in MPD mode where the server supports them.

## macOS screenshots

The queue and Now Playing view, including track metadata and playback controls.

![MMM-UI showing Now Playing, the queue, playback settings, and library shuffle](docs/screenshots/macos-queue.png)

In the MPD library, right-click a folder to play it now, queue it next, or add it to the end of the queue.

![MPD folder context menu showing Play Now, Queue Next, and Add to End](docs/screenshots/macos-folder-menu.png)

**Audio Outputs** lets you toggle individual outputs and adjust their volume on servers that support it.

![Individual output switches and volume sliders](docs/screenshots/macos-audio-outputs.png)

## Build

Requires macOS 14 or newer and the Swift Command Line Tools. From this directory:

```sh
./build-app.sh
open dist/MMM-UI.app
```

The build creates `dist/MMM-UI.app`. It uses no external package dependencies. The app is ad hoc signed; downloaded copies may trigger a Gatekeeper warning because they are not notarized.

## Controls

- Double-click a queue row to play; drag a row to reorder it.
- Choose **Local Files…** or **MPD Client** from the first macOS menu, **MMM-UI**. Local mode works without an MPD server and reads audio files recursively from a chosen folder. You can change the folder from the same menu.
- Click the source badge at the top right of the window to switch modes or connect to one of the five most recently used MPD servers.
- Choose **Move to Menu Bar** from the **MMM-UI** menu to hide the window while playback and queue filling continue. The music-note icon opens a menu with **Show Main Window**, playback controls, and **Quit MMM-UI**. On macOS 26 and newer, allow MMM-UI in **System Settings → Menu Bar → Allow in the Menu Bar**. Clicking MMM-UI in the Dock also restores the window if macOS does not show the icon. Closing the regular window still quits the app.
- Use Queue, Library, and Search from **Navigate**. Open the separate **Settings…** popup from **MMM-UI** (⌘,).
- The **Playback** menu and macOS media keys control the active player in either mode.
- Search **Next** inserts behind the current track. The Library offers Next and Add.
- In Local Files mode, folders in Library offer **Next** and **Add** for all audio tracks below them. **Add folder** in the header adds the currently open folder tree.
- In MPD mode, the folder context menu and **Queue Folder** add tracks recursively. Choose **Play Now** to start the first track, **Queue Next** to insert after the current track, or **Add to End** to append.
- In MPD mode, **Audio Outputs** in the lower right lists the selected server's outputs. Per-output volume controls appear when supported, including on compatible OwnTone servers.
- Settings can display the composer and file path, configure the connection in MPD mode, and keep a chosen number of random library tracks in the queue. The sidebar offers **Fill to 200 random tracks** in either mode.
- The optional **Show track changes by the camera** setting displays the new title in a small overlay at the top of the screen. The duration is adjustable from 1 to 30 seconds and defaults to 3 seconds. It is an app overlay near the Mac camera, not a system Dynamic Island API.
- In MPD Client mode, the app checks `http://SERVER:8000/` and `http://SERVER:3689/stream.mp3` when a server has no saved stream URL, and saves the first working audio stream with that server. A custom HTTP or HTTPS URL can be entered in Settings. The music-note button beside the playback controls switches local audio on or off; it stays disabled until the stream is reachable. MPD remains responsible for playback controls and the queue.
- Local mode quits immediately and stops local playback. In MPD mode, MMM-UI can optionally ask whether to pause MPD. Queue filling stops when the app exits; MPD retains its queue.

Settings and the local queue are stored in `~/Library/Application Support/s-mpc/settings.json` for compatibility with existing installations. Local and MPD shuffle settings are separate, and the local queue is restored when switching modes or restarting the app. On first launch, connection and display settings are read from A-mpd if present. Automatic filling starts disabled, so both apps can be installed without competing for the same queue. The MPD password remains in memory for the current session. Local files stay on this Mac; MMM-UI does not upload or index them in an external service.

The local library index is cached in `~/Library/Application Support/s-mpc/local-library.json` after the first scan to avoid reading every audio file on each launch. Use **Rescan library** in Settings after adding, removing, or retagging local files.
