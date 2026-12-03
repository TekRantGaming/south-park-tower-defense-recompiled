## Downloads

- **Windows:** SouthParkTD-v2.0.0-windows-x64.zip
- **Linux and Steam Deck:** SouthParkTD-v2.0.0-linux-x86_64.AppImage (or the `.tar.xz` of the same files)
- Already playing v0.1.0? Update from inside the launcher. Your game files, settings and saves are kept.

No game files are included: you need your own South Park: Let's Go Tower Defense Play! Xbox Live Arcade package (title ID `58410931`). The two add-ons, Bonus Challenge Levels and Unlock Professor Chaos, are optional. Getting started is in the [README](https://github.com/TekRantGaming/south-park-tower-defense-recompiled#readme).

A rebuild on the ReXGlue SDK v0.12.0 with the new TekRantGaming launcher.

### New
- **TRG Launcher v3**: a new home screen made for a controller as much as a mouse, with guided **Set up**, **Settings**, **Saves and install**, **Add to Steam** and one-click updates.
- **Both add-ons** can be added from your own copies: **Bonus Challenge Levels** (two more challenge levels) and **Unlock Professor Chaos**. None, one or both.
- **No shader stutter**: the game's shaders are built on your PC, for your graphics card, straight after setup (about two minutes, out of sight: the game window doesn't appear). They are checked before every start and built again if anything has damaged them.
- **Fully portable**: everything (game files, settings, saves, logs, caches) stays in the folder you unzip, or beside the AppImage on Linux. Nothing goes in AppData, Documents or your home folder.
- **RecompLauncher** support (`recomplauncher.json` is in the release).
- **Linux**: a `.tar.xz` of the same files alongside the AppImage. Needs glibc 2.38 or newer (Ubuntu 24.04, Fedora 39, SteamOS 3.6, Bazzite).
- **Achievement pop-up** shaped like the Xbox 360's, with the TRG chime (sound and volume in the launcher's settings).
- After the shaders are built, the note on how to get back to the launcher (hold **Back and Start**) offers **Play**, **Game settings** and **Play, and don't show this again**.
- The window is titled **South Park: Let's Go Tower Defense Play! Recompiled 2.0.0**, and the launcher and game have their icon and version information.
- The licences of everything the port is built from are in the `licenses` folders.

- **Language** in the launcher's settings: English, Deutsch, Español, Français, Italiano or Japanese, as before.

### Fixed
- The locked **HARD** difficulty on the game-mode screen is no longer drawn with garbled letters.
- **Button remapping now works in the menus too**, not only while playing a level.
- Closing the game's window could leave the game running in the background. It now closes properly.

### Removed
These v0.1.0 options are not in the new launcher:
- The **2x MSAA** switch (FXAA and texture filtering are still there).
- The **Full game / Trial** switch: the port is always the full game.
- The **F2 frame counter**.
- Picking **your own achievement sound** (`.wav`): the pop-up plays the TRG chime, with its volume in the settings.
- The bonus **Respect My Authoritah** pop-up the first time you played.

### Coming from v0.1.0
Update from the v0.1.0 launcher as usual: it installs v2.0 into the same folder and restarts into the new launcher, which moves your v0.1.0 game files and settings in and copies your saves from `Documents\south_park_td` (on Linux from `~/.local/share/south_park_td`; the old copy is left as it was). Then add either add-on from your own copies if you have them, under **Settings > Add-ons**.

You can also download v2.0 fresh: unzip it to a new folder and run **Set up**.

### Known issues
- **Xbox LIVE game** (online play) does not work. Local play does.

### Antivirus false positives
Some antivirus programs that are not up to date may flag south_park_td.exe as malware. This is a false positive: older machine learning detections can mistake parts of the game, such as its own renderer and its program icon, for something harmful. The fix is to update your antivirus to its latest version.

Kaspersky is the one most often reported. If you cannot update it, Kaspersky's free online check (OpenTIP) shows the file is safe.

Clean scans for this release:
- south_park_td.exe: [VirusTotal](https://www.virustotal.com/gui/file/75c5adb294275650e0ac6770e54d9d1f6eee61e1e0bf664b0a6b13927f18698d?nocache=1), [Kaspersky OpenTIP](https://opentip.kaspersky.com/75C5ADB294275650E0AC6770E54D9D1F6EEE61E1E0BF664B0A6B13927F18698D/?tab=upload)
- SouthParkTD-v2.0.0-windows-x64.zip: [VirusTotal](https://www.virustotal.com/gui/file/71b5d12d350c77a938a860d29705b88911cce724b7786df113e095486ea89dc6?nocache=1)

### SHA-256
- `SouthParkTD-v2.0.0-windows-x64.zip`: `71b5d12d350c77a938a860d29705b88911cce724b7786df113e095486ea89dc6`
- `SouthParkTD-v2.0.0-linux-x86_64.AppImage`: `d868e78077c7024e7fa568ac6b81e3434483c706ea5de73ea0354f168e82321f`
- `SouthParkTD-v2.0.0-linux-x86_64.tar.xz`: `b466d243626236149d4655b1f182f917c58bcc24a34b66c4f92ef09e00bbfa36`

The same hashes are in `SHA256SUMS.txt` in the release.

Bug reports and news: [TekRantGaming Discord](https://discord.gg/8eakYSvBZS)
