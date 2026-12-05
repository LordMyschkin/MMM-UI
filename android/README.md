# MMM-UI Android

This directory is the dedicated Android subproject for MMM-UI. It is currently a design and implementation plan, not an Android application or an APK. The macOS and Linux apps remain in their existing directories.

## Goal

Build an Android 15 music app with a familiar MMM-UI layout and two independent modes:

- **Local Files:** Browse a selected folder tree, queue files and folders, play audio on the device, and keep the local queue and settings between launches.
- **MPD Client:** Connect to an existing MPD server, browse its library, edit its queue, control playback, and remember the five most recently used servers. MPD plays audio through its configured output; the phone acts as a remote control.

Both modes should provide search, drag-and-drop queue ordering, random queue filling, a composer and optional file path, and a configurable track-change title display with a default of three seconds. The MPD and local queues must stay separate. The UI should adapt the existing desktop design to a phone screen rather than copy desktop menus.

## Planned platform approach

- Kotlin and Jetpack Compose for the Android interface.
- Android Media3 and a media session service for local playback and system media controls.
- The Android folder picker for access to a user-selected music tree.
- A separate MPD client layer using the MPD protocol; no second music database for random queue filling.
- An optional MPD stream player using a user-configured HTTP or HTTPS URL. When enabled in MPD mode, the phone should play the server's HTTP audio output while transport controls continue to control MPD. An empty URL should use the current MPD host on port 8000.
- Persistent preferences and queues in app storage. MPD passwords, if supported, need a separate security decision before implementation.

Android's system media notification and lock-screen controls will carry playback information. A short in-app title overlay can use the configured duration; the system may control how long its own notifications remain visible.
Android's network configuration must allow a user-selected plain HTTP stream when needed. The MPD server must be reachable from the phone and have its own HTTP audio output; the app will not proxy or transcode audio.

## Next step

Use [PLAN.md](PLAN.md) as the implementation checklist. No Android code, build files, signing keys, or release packages have been added yet.

References: [Android 15 SDK setup](https://developer.android.com/about/versions/15/setup-sdk), [Media3 background playback](https://developer.android.com/media/media3/session/background-playback), [Compose setup](https://developer.android.com/develop/ui/compose/setup-compose-dependencies-and-compiler).
