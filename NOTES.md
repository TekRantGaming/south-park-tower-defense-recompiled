# Technical notes

South Park: Let's Go Tower Defense Play! (XBLA, title `58410931`, `default.xex` 0.0.1.2, 8,499,200 bytes,
CRC32 `A21E2AF7`) on the prebuilt ReXGlue SDK v0.12.0 (v0.10.0 up to v0.1.0), with no SDK patches. Analysis data that comes from the game
(images, dumps, generated code) stays local and is git-ignored.

## v2.0 (2026-12): ReXGlue SDK v0.12.0, TRG Launcher v3, RecompLauncher

The sections after this one are the v0.1.0 notes; where they disagree, this one is current.

- **SDK v0.12.0** (`TitleApp`, `SettingsRegistry`, `sptd/src/main.cpp`). The old flat keys (`vsync`,
  `resolution_scale`, `license_mask`, `user_language`, `native_2x_msaa`...) are aliased to the v0.12 names in
  `sptd/src/settings.cpp`, so v0.1.0 settings files keep working and are not rewritten. Port defaults (full licence,
  windowed, cache in `{app.root}/cache`, `gpu.vsync` locked on: the game paces itself by the 60 Hz vblank) are set
  in the title layer. Every SDK module (`rex*.dll` / `librex*.so`) ships beside the program.
- **Launcher**: `launcher/` builds TRG Launcher v3 (`third_party/trg-launcher`, branch `portable-and-recomplauncher`)
  with this game's facts in `launcher/src/project.cpp`: the XBLA package (0.0.1.2, media ID `7F1BDFA7`), the two
  optional DLC (Bonus Levels `7A56F969...`, Professor Chaos `6C2A0E1B...`), shader preparing and checking, portable
  mode, the RecompLauncher entry points, and the projects row (1943 Reborn and King Kong pinned first, the rest
  shuffled each start; Tenorman's Revenge in, The Incredible Hulk out). Art: `docs/steam` (`tools/make_art.py`).
- **DLC** (`sptd/src/addons.cpp`): the launcher extracts each pack to `addons/dlc/<id>` and lists it in
  `addons.toml`; the game copies the listed packs into its content folder at start (marked `sptd-dlc.txt`) and
  removes packs it put there that are no longer listed. Tested with none (5 challenge levels), Professor Chaos alone
  and both (7 challenge levels).
- **Menus read keystrokes.** The game's menus are driven by `XInputGetKeystroke(Ex)` (`sub_82448908`,
  `sub_82448928`, any user), gameplay by `XInputGetState` (`sub_82448838`). Button remapping now applies to both
  (`RemapKeystroke`, `sptd/src/hooks_input.cpp`); in v0.1.0 it reached gameplay only. Scripted input (the shader
  warm-up, `SPTD_DEV_INPUT`) queues keystrokes as well as pad state.
- **Closing the window could hang the process**: `sub_821C6E58`, the D3D ring buffer's
  "make room", loops until the GPU's read pointer moves, asking `sub_821B9270` each time whether to keep waiting
  (it calls the GPU hang handler `sub_821C8B30` every 5 s and waits again). At shutdown the runtime stops the GPU
  before the game's main thread, so the loop never ends ("Guest thread 'Main XThread' still running after 2000
  ms" for ever). `sptd/src/hooks_frame.cpp` answers 0 once `rex::app::IsShutdownRequested()`. Found from a
  minidump of the hung process; closing at the title screen, in menus and in level 1 now exits 0.
- **Shaders** (nothing ships): after setup the launcher runs the game with `--sptd_prepare_shaders` in a hidden
  640x360 window with a throwaway save folder (`cache/shader-warmup`, removed after). The game plays a built-in
  script (`sptd/src/shader_prepare.cpp`, `kWarmup`): logos, title, Campaign, Normal, then Stan's House (level 1)
  into its first waves, 130 s from the first frame (about 136 s in all). Collection runs found 32 pipelines from 27
  shaders over the menus and level 1, and none more in level 2 or the other menus; the warm-up builds 28 of them
  and all 27 shaders, the rest are made the first time they are drawn. The manifest
  (`cache/shaders/shader-manifest.txt`, each store file's length and FNV-1a 64) is written at exit (`OnRelease`);
  the launcher (`verifies_shaders`) prepares again before Play when a store no longer matches, and the game deletes
  such a store at start and writes no manifest. The window never shows (`HideWindowsFromStart`, as in Outpost
  Kaloki X): 0 of 15,866 samples taken every 5 ms during a prepare were visible.
- **Language**: TRG Launcher v3 got `GameInfo::languages` (a Language section when set; submodule branch
  `portable-and-recomplauncher`); this port lists the package's six, written as `user_language` (aliased to
  `kernel.user_language`): 1 English, 3 German, 5 Spanish, 4 French, 6 Italian, 2 Japanese. French and Japanese
  checked in the menus.
- **"Ready", not a count**: the launcher keeps the progress file's last `done`/`total` as the number of shaders.
  The warm-up counts seconds, so the game writes 0 for both once done and the launcher shows "Ready".
- **Achievements**: the SDK draws the pop up; `sptd/src/achievement_chime.cpp` restyles it as the 360 pill and
  plays the TRG chime. `sptd/src/recomp_achievements.cpp` passes unlocks to RecompLauncher when
  `third_party/rl-achievements` is checked out; without it, stubs.
- **Saves** are written by the game on certain events (seen when the in-game settings are accepted), to
  `user/58410931/profile/User/63E83FFD..FFF` under the game's folder; reload checked.
- **v0.1.0 to v2**: the launcher is `south_park_td(.exe)` (v0.1.0's exe name) and the game `south_park_td_game`, so
  v0.1.0's updater (newest release, first `*-windows-x64.zip`, finds `south_park_td.exe`) installs the whole v2
  folder and restarts into the v2 launcher. `MigrateFromV1` (`launcher/src/project.cpp`) moves `game/` and the
  settings (`RenameV1Keys`: `camera_sensitivity` to `stick_sensitivity`, `vibration_strength` to `vibration`,
  `invert_rs_*` to `invert_*`, `map_*` to `remap_*`) into `games/south_park_td`, copies saves from
  `Documents\south_park_td\58410931` (Linux: `${XDG_DATA_HOME:-~/.local/share}/south_park_td`) when v2 has none,
  removes v0.1.0's leftovers and writes `v1-import.txt`. Tested with a harness built from v0.1.0's `updater.cpp`
  against a local fake GitHub. **Publish order**: `packages-vX` first, `vX` last.
- **RecompLauncher**: `recomplauncher.json` (validated against the schema); `--prepare --game= --dlc1= --dlc2=`
  installs, builds the shaders and writes `{data}/south_park_td_recompiled.prepared`; `--play` returns the game's
  exit code (4 not installed, 5 could not start).
- **Builds**: test aids (`SPTD_DEV_INPUT`, `SPTD_DEV_REMAP`, `SPTD_DUMP_IMAGE`) only in RelWithDebInfo
  (`SPTD_DEV_AIDS`); `tools\make_release.ps1` refuses a build that has them. Both exes have version information
  and the icon (bitmap entries only). The launcher is linked with `/guard:cf /CETCOMPAT /RELEASE` and a CodeView
  record; the game with `/CETCOMPAT /RELEASE` and a CodeView record, without `/guard:cf` (it would check every
  indirect call of the recompiled code). Linux: an apostrophe in the checkout's path (as in this one's) breaks
  SDL2's custom commands under Ninja; `tools/linux/build_linux.sh` adds `VERBATIM` to them
  (`tools/linux/sdl2_verbatim.py`).
- **Tested** (Windows): RecompLauncher route (hidden prepare, Play loads 28 pipelines, DLC added later), the
  launcher's own Download from a local fake GitHub, v0.1.0's updater to v2 with the migration, every launcher
  screen once under AddressSanitizer (no reports), a damaged store deleted and rebuilt, closing from the title,
  menus and level 1.
- **Tested** (Linux): WSL Ubuntu 24.04 (llvmpipe) as RecompLauncher runs the tarball: prepare with one pack, then
  both, Play; its own XDG data and cache folders stayed empty (PulseAudio writes its cookie under XDG config). ROG
  Ally (Bazzite, RADV): prepare with both packs (130 s), Play loads 29 pipelines from storage at 60 FPS, the AppImage
  opens the launcher with its portable folder beside it and nothing in the XDG folders.

## v0.1.0 notes

Prior art: [superheher/south-park-tower-defence-recomp](https://github.com/superheher/south-park-tower-defence-recomp)
(MIT) ported the game to Linux on ReXGlue v0.8.0 with 19 SDK patches. This port starts again from v0.10.0, which
already contains most of what those patches fixed, and reuses that project's findings where they still apply:
the setjmp/longjmp addresses, its list of indirectly called functions (`sptd/missing_funcs.toml`), the
XUsbcam stubs and the Present function.

## Code generation

- `generate_exception_handlers = true`: the game uses Win32 SEH. The generated PCH of v0.10.0 does not include
  `rex/platform/exceptions.h` (which defines `SEH_TRY`/`SEH_CATCH_ALL`/`SEH_END`) or, on Windows, `<excpt.h>`
  (`GetExceptionCode`). `src/seh_prelude.h` is force-included into the recompiled sources for that.
- `setjmp_address = 0x8242EEA0`, `longjmp_address = 0x8242EA70`: the image loader tries each decoder under
  setjmp and a failed decode longjmps back (found by the Linux port).
- `sub_824A0960` is given its real size (`0x578`): the analyzer ended it at `0x824A0DA4` while its branches reach
  `0x824A0E10..0x824A0EC8`, which left undeclared labels.
- The remaining "unresolved branch" lines in `codegen.log` (11) do not stop the build; none has been reached in
  testing so far.

## Imports

`XUsbcam*` (Xbox Live Vision camera) are not exported by the runtime. `src/stubs.cpp` returns `E_FAIL`, as a
console without a camera would.

## Crash at the title screen with a controller connected (fixed)

**Symptom:** guest read of `0x1A` in `sub_82101AF0` a few seconds after the title screen, but only when a
controller is connected.

**Cause:** at start-up the game reads its three title-specific profile settings (`0x63E83FFF/FFE/FFD`, its save
data) with `XUserReadProfileSettings` (`sub_824068F0`). The result handler (`sub_82298038`) accepts a setting
only when its source is `XSOURCE_DEFAULT` (1) or `XSOURCE_TITLE` (2) with binary data of the expected total size.
ReXGlue reports a never-written setting with source 0, so the game marks the player's slot as failed (state 2
in the per-user block at `0x828EB348 + user * 0xC68 + 0x954`), and `sub_82297C48` then returns null for the
signed-in player.

**Fix:** `src/profile_fix.cpp` hooks `sub_824068F0` and reports those three unwritten settings as source 1.
Saved data (source 2) is untouched. Earthworm Jim HD's fix for the same runtime behaviour (seeding empty binary
blobs) would not work here: this game requires the blobs' total size to match, so an empty blob is also
rejected.

## Frame rate

The game advances one simulation step per frame and paces itself to the console's 60 Hz vblank. Guest `vsync`
is forced on (`settings.cpp`); with it off the game runs as fast as the PC can draw. There is deliberately no
frame-rate setting. The F3 overlay's "FPS" is the host presenter; `Guest FPS` in the log (from the Present hook,
`sub_821BFF48`) is the game's own rate and measured 60.0 in menus.

## Launcher

TRG Launcher 1.1.0 (`third_party/trg-launcher`), integrated like Earthworm Jim HD: install from the player's own
STFS package with title ID and `default.xex` CRC checks, display/graphics/gameplay/controls pages, achievements
(names and icons read from the player's `default.xex` on first play), updater, F11 / Alt+Enter fullscreen.

Controller remapping hooks `sub_82448838` (the title's `XInputGetState` stub: a branch to
`XamInputGetState(user, flags, state)`, so the state pointer is `r5`) and `sub_82448840` (`XInputSetState`).

## Online co-op (0.2.1)

The game's Xbox LIVE mode (4 players, host and peers, VDP game socket on port 1000) runs over a layer in
`sptd/src/online`, with two transports under it. Setting `sptd_online`: `auto` (Steam when it starts, else direct),
`steam`, `direct`, `off`.

- `live_signin.cpp`: player 1 is signed in to LIVE with a XUID made from the network id (`0x0009` + 48 bits) and
  the Steam or direct name; privileges granted. Overrides the SDK's sign-in exports.
- `vnet.cpp`: the game's sockets (NetDll socket, bind, WSASendTo, WSARecvFrom, select, ...) become virtual
  sockets carried by the transport; XNet (XNADDR with `SPTD` + network id, XnAddrToInAddr, Connect, QoS) answered
  from the same ids. All NetDll exports take the caller type first (r3); the 9th argument on is on the stack.
- `sessions.cpp`: XGI session messages (XMsgStartIORequest app 0xFB: create, delete, join, leave, start, end,
  search, search by id, details) and XUserMuteListQuery; the host's session (info, details, QoS data) is
  advertised by the transport. Accepted invites go to the game as `XN_LIVE_INVITE_ACCEPTED` with
  XInviteGetAcceptedInfo (the game's library copy, `sub_82406EE8`) answered.
- `transport_steam.cpp`: Steamworks flat API, loaded at run time (`steam_api64.dll` / `libsteam_api.so` beside the
  exe, from the SDK in `tools/steamworks`, git-ignored; builds without it have direct only). App 480, manual
  callback dispatch, lobbies (`sptd_product` + `sptd_build` keys, the advert in hex chunks), rich presence
  `+connect_lobby`, SteamNetworkingMessages for packets. Same approach as King Kong Recompiled.
- `transport_direct.cpp`: UDP (default port 27090, the next of 8 when taken), `SPTD` packets: hello, find, advert,
  data, ping, version, intro, punch. Peers relay through the host; the host introduces each pair (at once when a
  player says hello, and again when it relays for them) and a pair whose punches are answered both ways talks
  directly, back to the relay after 5 quiet seconds. `--sptd.online_join=host[:port]` (which makes the game a
  direct one even with Steam running) asks that host for its game and joins it as an invite; no answer in 20 s is
  shown to the player and the asking goes on for two more minutes. A port of another wire version answers a find
  with its fingerprint, shown as "a different version". The direct id is stored in `user/online-id.txt` with the
  PC's name, so a copied game folder makes its own.
- Order: the game's frames carry a per-peer sequence and a per-start run id (`vnet.cpp`). A frame ahead of its turn
  waits up to 100 ms for the ones before it; late and second copies are dropped. Both transports go through it.
- `online_notice.cpp`: notices from the network layer (no answer, other version, Steam offline, invites without the
  overlay) as an ImGui box in the game's window; the pad is the box's while it shows (`hooks_input.cpp`).
- The fingerprint (lobby key and the direct version answer) is the protocol's, `sptd-net1`, not the release: change
  it with the direct transport's `kWire` only when what players send each other changes.
- The launcher (TRG Launcher, `launcher/src/project.cpp`): an Online section of the game's settings
  (`GameInfo::sections`, trg-launcher branch `sptd-0.2.1-online`) writes `sptd_online`, `sptd_online_name`,
  `sptd_online_port` and `sptd_online_lan`; its Join a game by address row starts the game with
  `--sptd_online_join=<address>` and keeps the last address in the launcher's own settings (`sptd_join_address`).
- Packaging: `steam_api64.dll` goes in the Windows zip with the game's DLLs; `tools/linux/build_appimage.sh` copies
  `libsteam_api.so` from beside the game.

Lessons (each one cost a session):

- Without an overlapped, XSessionJoinRemote and friends read GetLastError() for the answer: a synchronous
  XMsgStartIORequest must set the guest thread's last error (KTHREAD +0x160). A stale error there made the host
  drop every joiner with 0x807A1017.
- A receive left waiting keeps only the data buffers, from and fromlen: the WSABUF array and the flags word are on
  the caller's stack. Reading or writing them at completion zeroed a saved r29 in a UI handler and crashed the
  joiner at game start.
- The Xbox 360 XINVITE_INFO is 84 bytes: invitee XUID, inviter XUID, title id, host XSESSION_INFO at +20, flag.
- The session nonce must be the same on every PC (made from the XNKID); XNetInAddrToXnAddr answers the current
  session's XNKID.
- Guest writes from network threads stop once shutdown is requested (the title's memory goes in OnStop).
- The game's join drops the joining player (807A1002 on the joiner, 807A100A on the host) when the host's burst of
  join messages arrives crossed or with a gap: Xbox LIVE kept a peer's packets in order. Hence the ordering above;
  with it, four players join through 10% loss and 120 +/- 60 ms per hop (test builds' `SPTD_NET_SIM`).
- A new player has about a second, once the host sends the member list, to connect to every other player; over the
  host's relay that is four trips each way, which is why the host introduces players at hello.

Test: `SPTD_NET_TRACE=1` logs the network, session and LIVE calls and, in test builds (SPTD_DEV_AIDS), the game's
connection layer and the first near-null guest fault. `tools/testrun.ps1 -TestSlot <name>` runs a second copy.
Test builds only: `SPTD_NET_SIM="loss=10,delay=120,jitter=60,dup=3"` makes a copy's sends act like a bad internet
link (each copy sets its own, so both directions suffer), and `wire=2` makes it speak another wire version.

## Developer aids

- `--sptd_null_trace=true` logs a symbolized host stack when guest code touches the guest null page (Windows).
- `SPTD_DUMP_IMAGE=<file>` writes the decrypted guest image; `tools/ppc_dis.py` disassembles it.
- `sptd-dev` preset builds `src/dev_trace.cpp` (hooks used while finding the profile bug).
- `tools/dump_stack.py` symbolizes a crash dump's stack without a debugger.

## Not done yet / known issues

- Gameplay has had short tests: menus, game modes, the opening movie and the first waves of the school-yard
  level. A full play-through, saving and reloading, and the other modes still need testing.
- The game also asks for `Media\Assets\Movies\en-en\sp_xbox_0_intro.wmv`, which the package doesn't have, and
  `Frontend\Graphics\en-en\*.png`; it carries on without them (the opening movie still plays).
- The launcher's title-screen art is taken from the first non-dark frame from 32 s after the first frame (the
  game shows black for ~30 s at start); the first version captured a black frame at 20 s.
- On the game-mode screen, the locked "HARD" entry draws with garbled letters; not yet checked against a console.
- Online: tested on one PC (2 and 4 copies over direct UDP, also through `SPTD_NET_SIM`; joining by address from
  the launcher; the release exe joining on a hidden desktop; Steam init, lobby and lobby list) and between this
  PC and the Ally (Bazzite, Wi-Fi LAN; `tools/linux/ally/sptdrun.sh join|host|steam`): the Linux release joining by
  address and playing, three players with the Ally and a second PC copy on the direct path, the Ally hosting (the
  `sptd-linux-relwithdebinfo` test build) found by the PC's Quick Match, and a Steam lobby on Linux. NAT over the
  internet and Steam invites between two accounts are untested (one Steam account on both machines).
