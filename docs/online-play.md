# Playing online

South Park: Let's Go Tower Defense Play! Recompiled brings back the game's **Xbox LIVE Game** mode: online co-op for up to four players, from the game's own menus. Windows and Linux players (Steam Deck too) can play in the same game.

There are two ways to connect. Pick one under **Online** in the game's settings in the launcher (**Settings > Online > Online play**):

| | **Steam** | **Direct IP** |
| --- | --- | --- |
| Best for | Playing with Steam friends | Playing on your own network, or without Steam |
| Router setup | None | The host forwards a port (over the internet only) |
| Firewall | Nothing to change | The host lets the game through |
| How friends join | Steam invite, your name in their friends list, or Quick Match | Quick Match on your network, or **Join a game by address** |

**Auto** (the default) uses Steam when Steam is running and Direct IP when it isn't. **Off** keeps the game offline.

> [!IMPORTANT]
> Everyone in a game must use the **same way** (all Steam, or all Direct IP) and the **same version** of the port, and everyone needs their own copy of the game. Steam players never see direct games, and direct players never see Steam games.

- [Playing over Steam](#playing-over-steam)
- [Playing over Direct IP](#playing-over-direct-ip)
- [What the messages mean](#what-the-messages-mean)
- [Linux and Steam Deck](#linux-and-steam-deck)
- [Your settings](#your-settings)

## Playing over Steam

### What you need

- **Steam installed, running and signed in** on every player's PC, before the game starts.
- The players you want to invite on your **Steam friends list**.
- For invites from inside the game, the **Steam overlay**. Steam can only add its overlay to games it knows about, so **add the port to your Steam library** and start it from Steam:
  1. Open the launcher and press **Add to Steam** on its Home screen. It adds the port to your library with its artwork. Steam has to be closed while it does this: the launcher offers **Close Steam and add**.
  2. From then on, start **South Park: Let's Go Tower Defense Play!** from your Steam library.

  Started outside Steam, online play over Steam still works, but the overlay may not appear: then invite from your Steam friends list instead (below).

Nothing needs setting up on your router or firewall: Steam connects the players.

### Hosting

1. Start the game, open **Xbox LIVE Game** and choose **Create New Game**.
2. Wait in the lobby. Friends can now find you.
3. Invite them from the game's **Friends** screen (the Steam overlay's invite window opens), **or** open your Steam friends list, right-click a friend and choose **Invite to Game**.
4. When everyone is in, press **Start**.

### Joining

- **From an invite:** start the game first, then accept the invite in Steam.
- **From the friends list:** start the game, then right-click the host's name in your Steam friends list and choose **Join Game**.
- **Quick Match** or **Search for Game** in **Xbox LIVE Game** list the open Steam games of this port.

### Spacewar

Ports like this one, which have no Steam page of their own, use Valve's free test app **Spacewar** (app 480) for online play. That's why Steam shows you as **playing Spacewar**. You don't need to install anything for it.

If you accept an invite while the game isn't running, Steam may try to start or install Spacewar instead. Cancel that, start the port, and accept the invite again (or use **Join Game** on the host's name).

## Playing over Direct IP

Direct IP connects the players' PCs to each other without Steam, over **UDP port 27090** (you can change it under **Online > Port**).

### On the same network (LAN)

Nothing to set up on your router. Everyone sets **Online play** to **Direct IP** (or leaves it on Auto with Steam closed). The host chooses **Create New Game**; the others choose **Quick Match** or **Search for Game**, and the host's game shows up by itself. **Games on this network** must stay on under **Online** (it is by default).

If it doesn't show up, the host's firewall is the usual cause: see [Firewall](#firewall). You can also join by the host's local address (`192.168.x.x`), as below.

### Over the internet

> [!NOTE]
> Hosting over the internet needs changes to the host's **router** and **firewall**. We can't help with those: every router and network is different. This guide says what's needed; your router's manual or your internet provider can tell you how. If it's too much trouble, play over Steam instead.

**The host needs:**

1. **Online play** set to **Direct IP** (not Auto), so the game is hosted where the others can find it.
2. **Port forwarding:** on their router, **UDP port 27090** forwarded to their PC's local address. (If they changed the port under **Online > Port**, forward that one.) A fixed local address for the PC (a DHCP reservation on the router) stops the forward breaking later.
3. **Firewall:** the game allowed through it, on the network type they're using: see [Firewall](#firewall).
4. **An internet connection that can be reached from outside:** see [Connections that can't host](#connections-that-cant-host).
5. Their **public IP address**, to give to the others (search for "what is my IP" on the host's PC).

Then the host chooses **Create New Game** and waits in the lobby.

**The others need** nothing on their router or firewall. They:

1. Press **Join a game by address** under **Online** in the launcher and type the host's address, for example `203.0.113.5`, or `203.0.113.5:27095` if the host uses another port.
2. The game starts and goes straight into the host's lobby, as if they'd accepted an invite. Joining by address always plays over Direct IP, whatever **Online play** is set to. The launcher remembers the last address.

Without the launcher, start the game with `--sptd.online_join=<host address>`.

### Firewall

The **host's** firewall must let the game in. Joining needs no firewall change.

- **Windows:** the first time you host, Windows asks whether to let `south_park_td_game.exe` through the firewall. Tick **both private and public networks** and press **Allow**. If you said no, or the game still can't be reached, open **Allow an app through Windows Firewall** (search for it in the Start menu), press **Change settings**, and tick both boxes for `south_park_td_game.exe`. Other security programs with their own firewall need the same.
- **Linux:** if your system has a firewall switched on (firewalld, ufw), allow **UDP port 27090** in. For example `sudo ufw allow 27090/udp`, or `sudo firewall-cmd --add-port=27090/udp --permanent && sudo firewall-cmd --reload`.

### Connections that can't host

Some internet connections share one public address between many customers (**CGNAT**): many mobile data, satellite and some fibre and cable connections. Nothing can be forwarded on those, so they can't host direct games over the internet (they can still join). A **VPN** in the way does the same.

A sign of CGNAT: the address your router shows as its internet (WAN) address is different from the one "what is my IP" shows, or starts with `100.64` to `100.127`. Your internet provider may give you a public address if you ask. Otherwise, use Steam, or let a player with a normal connection host.

Direct games use IPv4 addresses (`203.0.113.5`) or host names (`myhost.example.net`). IPv6 addresses aren't supported.

## What the messages mean

When something goes wrong while connecting, the game shows a message box. Press **A** (or Enter) to close it.

- **"No answer from ..."** (joining by address): nothing answered at that address yet. The game keeps trying for two more minutes, so the host still has time to open their lobby. Check the address and port, that the host is waiting in their lobby with **Online play** set to **Direct IP**, the port forward, and the host's firewall. On the same network, use the host's local address or **Quick Match**.
- **"This game is a different version"**: the host's port is older or newer than yours, and the two can't play together. Everyone should update to the latest release.
- **"Invite from your Steam friends list"**: the Steam overlay isn't available in the game's window, or your game isn't open on Steam yet. Invite from your Steam friends list (right-click a friend, **Invite to Game**), or start the game from your Steam library (see [What you need](#what-you-need)).
- **"Steam is offline"** or **"Steam closed"**: online play over Steam stops. Once Steam is running and online again, restart the game.
- **"That game is not open any more"**: the game you were invited to has closed or started without you. Ask the host to create a new game and invite you again.

## Linux and Steam Deck

Everything above works the same on Linux, and Linux and Windows players can be in the same game.

- **Steam Deck (Game Mode):** add the port to Steam with **Add to Steam** in the launcher (in Desktop Mode), then start it from your library in Game Mode. The overlay and invites work from there.
- **Direct IP hosting:** see [Firewall](#firewall) for Linux.

## Your settings

All under **Online** in the game's settings in the launcher (also in RecompLauncher's settings, or in `south_park_td.toml` beside the game):

| Setting | In the file | What it does |
| --- | --- | --- |
| Online play | `sptd_online` | `auto` (default), `steam`, `direct` or `off` |
| Name in direct games | `sptd_online_name` | Your name in direct games. Empty uses your Windows or Linux user name. Over Steam your Steam name is used |
| Port | `sptd_online_port` | The UDP port for direct games (default 27090). A second copy of the game on the same PC takes the next free one |
| Games on this network | `sptd_online_lan` | Whether games on your own network show up in Quick Match |
| Join a game by address | | Starts the game straight into the lobby of the host at that address |

## Still stuck?

Please [open an issue](https://github.com/TekRantGaming/south-park-tower-defense-recompiled/issues) or ask on the [Discord](https://discord.gg/8eakYSvBZS). Say which way you play (Steam or Direct IP), whether you host or join, the message you see, and attach the newest log from `games\south_park_td\logs` (**Saves and install** in the launcher opens the folder). For router and firewall setup, please use your router's manual or your internet provider: we can't support those.
