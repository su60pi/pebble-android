# Security Policy

## What Pebble Android is (and isn't)

**Pebble Android** (`su60pi/pebble-android`) is an Android port of **[Pebble](https://github.com/thebriangao/pebble)**, originally created by **Brian Gao** (`@thebriangao`). It runs the Swift `PebbleCore` engine inside an Android OpenGL ES 3.0 shell (`minSdk = 26`, Android 8.0+).

- **No accounts, no cloud servers, no telemetry.** There are no analytics, no ads, no update checks, and no user credentials stored.
- **Optional local LAN multiplayer only.** The app requests `INTERNET` and `ACCESS_WIFI_STATE` solely for optional offline Wi-Fi/hotspot **UDP multiplayer on port `19132`**. When you are not hosting or joining a LAN game, the app makes no network connections.
- **App-internal storage.** Saved worlds, chunks, player data, and settings are stored inside the app's private Android `filesDir` directory (no external storage permissions requested).

## Attack surface

If you're auditing Pebble Android, these are the main surfaces that handle untrusted or external input:

| Surface | Where | Notes |
|---|---|---|
| LAN UDP multiplayer | `android_app/app/src/main/java/com/pebble/android/LanMultiplayer.kt` | Unencrypted, unauthenticated UDP on port `19132` (`JOIN`, `WELCOME`, `P`, `B` messages). Parses player state, world seed/position handshake, and block edits. **Only use on trusted local Wi-Fi networks or hotspots.** |
| Native JNI / C-ABI bridge | `Sources/PebbleAndroid/Bridge.swift`, `android_app/app/src/main/cpp/pebble_gl.cpp` | Passes world meshes, icons, mob models, crafting grids, and chat/cheat commands between Kotlin, C++, and Swift `PebbleCore`. |
| Save files & chunks | `Sources/PebbleCore/Game/Saves.swift` | On Android, uses a disk-backed `#else` fallback storing JSON metadata and binary chunk files under `filesDir`. |
| Settings & preferences | `Sources/PebbleCore/Game/Settings.swift`, `MainActivity.kt` | Plain JSON via `Codable` and Android `SharedPreferences` (`pebble_prefs`). |
| Chat / cheat commands | `Sources/PebbleAndroid/Bridge.swift` (`pb_run_command`) | Parses in-game `/give`, `/tp`, `/locate`, `/dim`, `/summon`, `/time`, `/weather`, `/gamemode`, `/heal`, etc. |

### Known limitations
- **LAN multiplayer is unauthenticated and unencrypted.** Anyone on the same Wi-Fi network can send spoofed position or block-edit packets to port `19132` while hosting/joining is active.
- Debug builds are currently distributed for testing rather than Play Store release-signed builds.

## Reporting a vulnerability

- **Android port issues (`android_app/`, `Sources/PebbleAndroid/`, LAN multiplayer):**
  - Open a private security advisory on **[su60pi/pebble-android](https://github.com/su60pi/pebble-android/security/advisories)** (or a regular [GitHub issue](https://github.com/su60pi/pebble-android/issues) for plain crashes/bugs).
  - Include: Android version, device model/SoC, steps to reproduce, and any relevant logcat output.
- **Upstream `PebbleCore` or macOS engine issues:**
  - Please report directly to the original upstream repository **[thebriangao/pebble](https://github.com/thebriangao/pebble)** (`briangaoo2@gmail.com` with subject `[pebble security]`).

There is no bug bounty; reporters will be credited in release notes.

## Supported versions

Only the latest release (`v1.2.0`+) is supported. Fixes ship in the next release.
