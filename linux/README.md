# MMM-UI for Linux

Native Qt 6 desktop version of MMM-UI for Arch/Xfce. It supports a local music folder or an MPD server, a queue, library browser, search, random queue filling, a system tray menu, and MPRIS media controls.

## Build on Arch

```sh
sudo pacman -S --needed qt6-base qt6-multimedia qt6-multimedia-ffmpeg taglib
qmake6 mmm-ui-linux.pro
make -j$(nproc)
./mmm-ui-linux
```

Choose the local music folder in **Settings**. The first library scan builds a metadata cache under Qt's per-user application data directory; use **Rescan local library** after changing the folder contents. MPD is configured in **Settings**. On first launch, an existing A-mpd host, port, and shuffle preference are imported. The two modes keep separate queues. The Xfce panel's notification area displays the music-note icon; its menu contains playback controls and **Show Window**. MPD passwords stay in memory for the current session.

The queue supports double-click to play and drag to reorder. Double-click a search result to insert it immediately after the current track. The sidebar controls random, repeat, consume, automatic queue filling, and a one-click fill to 200 tracks. Xfce media keys can control the player through its MPRIS interface.

Settings can optionally show a desktop notification when the track changes. Its duration is adjustable from 1 to 30 seconds and defaults to 3 seconds. Local playback needs a working PipeWire or PulseAudio output. On the current `prox-eos` desktop PipeWire exposes only `auto_null` (a dummy sink), so local audio will be silent until an output device is configured; MPD playback uses the MPD server's output instead.

In MPD Client mode, the app checks `http://SERVER:8000/` and `http://SERVER:3689/stream.mp3` when a server has no saved stream URL. A working audio stream is saved with that server; custom HTTP or HTTPS URLs can be entered in Settings. The music-note button beside the playback controls switches local audio on or off and stays disabled when the stream is missing or unreachable. Playback controls and queue changes still go to MPD. The local audio device must be configured for sound from this computer.

## Arch package

```sh
makepkg -f
sudo pacman -U ./mmm-ui-linux-0.1.0-12-x86_64.pkg.tar.zst
```
