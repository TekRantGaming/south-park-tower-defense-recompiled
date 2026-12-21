## Downloads

- **Windows:** SouthParkTD-v2.1.0-windows-x64.zip
- **Linux and Steam Deck:** SouthParkTD-v2.1.0-linux-x86_64.AppImage (or the `.tar.xz` of the same files)
- Already playing v2.0.0 (or v0.1.0)? Update from inside the launcher. Your game files, settings and saves are kept.

No game files are included: you need your own South Park: Let's Go Tower Defense Play! Xbox Live Arcade package (title ID `58410931`). The two add-ons, Bonus Challenge Levels and Unlock Professor Chaos, are optional. Getting started is in the [README](https://github.com/TekRantGaming/south-park-tower-defense-recompiled#readme).

Online co-op is back.

### New
- **Xbox LIVE Game works again**: online co-op for up to four players, on Windows and Linux, either way round.
- **Over Steam**: with Steam running, your Steam name is your gamertag and nothing needs setting up on your router. Host with **Create New Game**; friends join through a Steam invite, **Join Game** in their friends list, or **Quick Match** / **Search for Game**. Steam shows you as playing Spacewar (app 480), the usual way for ports without their own Steam page.
- **Over direct IP**, without Steam: games on your own network show up in **Quick Match** and **Search for Game**. Over the internet, the host forwards UDP port 27090 and friends use **Join a game by address** in the launcher.
- **Online** section in the game's settings in the launcher: Auto, Steam, Direct IP or Off, your name in direct games, the port, and **Join a game by address**.
- **Clear messages when joining goes wrong**: no answer from the address, a player on a different version, Steam going offline, and invites when the Steam overlay isn't available. Each says what to check. The [README](https://github.com/TekRantGaming/south-park-tower-defense-recompiled#playing-online) has the full list.
- Built to cope with real internet connections: packets that arrive late, out of order or not at all no longer drop players, and players in a direct game talk to each other straight away instead of always through the host.

### Known issues
- Online play has been tested between a Windows PC and a Linux handheld on one home network, and with four players on one PC through a simulated bad connection. Games over the internet and Steam invites between two different Steam accounts haven't been tried yet: please report anything that goes wrong.
- Everyone in a game must use the same way (all Steam, or all direct IP), and the same version of the port.
- Some internet connections (mobile data, many satellite and some fibre connections, or a VPN) can't host direct games. Use Steam, or let another player host.

### Antivirus false positives
Some antivirus programs that are not up to date may flag south_park_td.exe as malware. This is a false positive: older machine learning detections can mistake parts of the game, such as its own renderer and its program icon, for something harmful. The fix is to update your antivirus to its latest version.

Kaspersky is the one most often reported. If you cannot update it, Kaspersky's free online check (OpenTIP) shows the file is safe.

Clean scans for this release:
- south_park_td.exe: [VirusTotal](https://www.virustotal.com/gui/file/1f15cc139b5bfdca4b14a34346670446c52980364fabe02580d603aa631805d4?nocache=1)
- south_park_td_game.exe: [VirusTotal](https://www.virustotal.com/gui/file/dea6600a46a2645682e0cb9478730327d91d84310bf36303706e33276f7ee158?nocache=1)
- SouthParkTD-v2.1.0-windows-x64.zip: [VirusTotal](https://www.virustotal.com/gui/file/89d649a85ae54f3ab36c161fff9091a85603c0da76f0b983f3c3aadf82c8ea3b?nocache=1)

### SHA-256
- `SouthParkTD-v2.1.0-windows-x64.zip`: `89d649a85ae54f3ab36c161fff9091a85603c0da76f0b983f3c3aadf82c8ea3b`
- `SouthParkTD-v2.1.0-linux-x86_64.AppImage`: `5c521ea406a171e31a6406bf786cb1456423aa29f885efa24db756ed0d282255`
- `SouthParkTD-v2.1.0-linux-x86_64.tar.xz`: `0383ca4f6e052382a410469ffe2572760c628994fd339ff1cd7eda9be1e61b28`

The same hashes are in `SHA256SUMS.txt` in the release.
