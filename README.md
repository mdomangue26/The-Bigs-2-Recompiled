# The Bigs 2 — PC port (static recompilation)

A native Linux, Windows, Mac and PlayStation 5 port of *The Bigs 2* (Xbox 360,
2K Sports, 2009), made by recompiling the original Xbox 360 executable to C++ with the
[ReXGlue SDK](https://github.com/rexglue/rexglue-sdk).

**No game files are included.** You need your own copy of the disc (an `.iso`
dump). Ready-made builds are on the
**[Releases](https://github.com/mdomangue26/The-Bigs-2-Recompiled/releases)** page; to build
it yourself, see **[Building](docs/BUILDING.md)**.

## Features

- **Runs natively** on Linux (desktop and Steam Deck AppImages), Windows, and
  Apple Silicon Macs (**experimental**, see [Mac](#mac)), and on jailbroken
  PlayStation 5 consoles (see [PlayStation 5](#playstation-5)).
- **Sharper picture**: renders at 2x (1440p) by default, with 1x and 3x (4K)
  available.
- **Ultrawide screens**: `aspect_ratio = "ultrawide"` (settings menu: *Aspect
  ratio* -> *Wider camera*) widens the camera itself on a 21:9 or 32:9 screen,
  so you see more of the field at the sides with nothing cropped or distorted.
  See [Ultrawide screens](#ultrawide-screens).
- **Daylight for day games** (optional): the original tints every day game
  orange, like dusk. *Day lighting* in the settings menu makes them look like
  early afternoon.
- **Optional 60 fps** in matches (the original runs matches at 30).
- **Steam Deck build** with Deck-tuned defaults; works in Game Mode.
- **Setup screen** on first launch: pick your disc image and it's extracted
  once. Works with mouse, keyboard, controller and touchscreen.
- **Settings menu in the game's own style**: open it from **RECOMP SETTINGS**
  on the main menu, with **F4**, or by holding **Back + Y** on a controller.
- **Online play** against a friend, over the internet or a home network:
  **ONLINE** on the main menu lets you host a game or join one by IP
  address (see [Online play](#online-play)).
- **Achievements list**: the settings menu's Achievements tab shows every
  achievement and what is unlocked, and the unlock pop-ups are larger.
- **Main menu additions**: RECOMP SETTINGS and EXIT GAME at the bottom.
- **Controller button remapping** and **keyboard controls**, both editable in
  the settings menu.
- **PlayStation button icons** (optional): *Button icons* on the settings menu's
  Controls tab shows PlayStation buttons in the game's prompts and menus.
- **On-screen keyboard**: name your created player with a controller, a
  keyboard or a mouse.
- **Player editor**: change any player's ratings, pitches and special ability
  in the settings menu (see [Editing players](#editing-players)).
- **Portable**: settings, saves, logs and the extracted game live next to the
  AppImage or the Windows `.exe`.
- Saving and loading work.

## Support

If you enjoy the port and want to support its development, you can leave a tip
on Ko-fi: **[ko-fi.com/mdomangue](https://ko-fi.com/mdomangue)**. It's entirely
optional; the port is free, and every feature is available to everyone.

## Getting started

1. Download the latest release from the
   **[Releases](https://github.com/mdomangue26/The-Bigs-2-Recompiled/releases/latest)** page:
   - Linux: `TheBigs2-x86_64.AppImage` (make it executable:
     `chmod +x TheBigs2-x86_64.AppImage`, or tick *Allow executing* in its
     properties)
   - Steam Deck: `TheBigs2-SteamDeck-x86_64.AppImage`
   - Windows: `TheBigs2-windows-x64.zip` (unzip it)
   - Mac (Apple Silicon): `TheBigs2-macos-arm64.zip` (see [Mac](#mac))
   - PlayStation 5 (jailbroken): `TheBigs2-PS5.zip`, see
     [PlayStation 5](#playstation-5)

   Or build it yourself (see **[Building](docs/BUILDING.md)**).
2. Put it in a folder of its own, ideally with your `.iso` next to it.
3. Run it. The setup screen asks for the disc image (an `.iso` in the same
   folder is preselected), extracts it once, and the game starts.

Everything the game writes stays in that folder:

```
TheBigs2-x86_64.AppImage   (or thebigs2.exe)
game/      the extracted game files
config/    thebigs2.toml (settings)
saves/     profile, save games, achievements
cache/     shader cache
logs/
```

Move or back up the folder as a whole. If the folder can't be written to, the
game uses `~/.config/thebigs2` and `~/.local/share/thebigs2` (Linux) or
`%APPDATA%\thebigs2` (Windows) instead.

**Requirements:** a GPU with Vulkan support and a current driver. Linux needs
glibc 2.38 or newer (Ubuntu 24.04, Fedora 39, current Arch or SteamOS).
Windows needs 64-bit Windows 10 or 11. The Mac build needs an Apple Silicon
Mac (M1 or newer) with macOS 13.3 or newer.

## Key commands

| Keyboard | Controller | Does |
|---|---|---|
| F4 | hold Back + Y (1 second) | Settings menu |
| F10 | hold Back + Start (2 seconds) | Quit the game |
| F3 | | Overlay with the frame rate |
| F7 / Backtick | | Achievements / console |

You can also quit with **EXIT GAME** on the main menu.

**In the settings menu:** LB / RB (Page Up / Page Down) switch tabs, up and
down pick a setting, left and right change it. Start (Ctrl+S) saves, Y saves
and quits, B (Escape) closes. Some settings apply at once, the others after a
restart; the menu marks which.

### Playing with the keyboard

The keyboard works as player 1's controller, alongside a gamepad:

| Controller | Keys |
|---|---|
| A / B / X / Y | `;` or Space / `'` or Backspace / L / P |
| LB / RB | 1 / 3 |
| LT / RT | Q or I / E or O |
| Back / Start | Z or Tab / X or Return |
| Left stick (click) | W A S D (F) |
| Right stick (click) | arrow keys (K) |
| D-pad | Shift + arrow keys |

Change the keys on the settings menu's **Keyboard** tab, and remap controller
buttons on its **Controller** tab (e.g. swap A and B). Button remapping takes
effect after a restart.

## Online play

Two players, each with their own copy of the game, play a full match against
each other. Xbox Live is long gone; the port stands in for it, and the game's
own peer-to-peer code does the rest. The game's Xbox Live menus and messages
say "Online" instead.

1. Both players: **ONLINE** on the main menu. Set your **player name** (up
   to 8 letters or digits; the two names must differ).
2. One player picks **HOST A GAME**. The page shows this computer's
   addresses: give one to your friend. Then **START HOSTING**, and in the
   game's menus **QUICK MATCH**, **SEARCH**, then **CREATE GAME** (X).
3. The other picks **JOIN A GAME**, enters the host's address (keypad or
   keyboard) and **CONNECT**s, then **QUICK MATCH** and **SEARCH**: the
   host's Game Room comes up.
4. Both press **A (Ready)**, then pick sides, teams and lineups as usual.

Which address to use:

| Setup | Address | Router |
|---|---|---|
| Same home network | The host's home address (e.g. `192.168.1.20`) | Nothing to do |
| [Tailscale](https://tailscale.com) (or another VPN) on both computers, **recommended** over the internet | The host's Tailscale address (`100.x.y.z`) or machine name | Nothing to do |
| Over the internet without a VPN | The host's public IP | The host forwards **TCP 51000** and **UDP 1795** to their computer |

Good to know:

- Online matches always run at 30 fps (the game's own rate), whatever
  `frame_rate` says.
- Once you've opened ONLINE, the game counts as signed in to Xbox Live
  until you quit; offline modes still work as before.
- Both players should run the same release. Linux against Linux has been
  tested; Linux against Windows not yet.
- Leaving works like on the console: the other player gets "Opponent has
  exited match" and can host or join again without restarting.
- Leaderboards, Lobby, roster downloads and gamer cards were Xbox Live
  services and aren't supported.
- The two achievements that needed ranked Xbox Live matches are removed, and
  the other 35 still add up to 1000 G.

Details for developers: [docs/ONLINE.md](docs/ONLINE.md).

## Settings

The settings menu edits `config/thebigs2.toml`. You can also edit the file by
hand: every setting is listed in it with an explanation. The main ones:

| Setting | Default | |
|---|---|---|
| `fullscreen` | `true` | `false` for a window |
| `display_resolution` | `"desktop"` | Window size or fullscreen mode, e.g. `"1920x1080"` |
| `resolution_scale` | `2` (Mac, Deck: `1`) | Render scale: `1` = 720p, `2` = 1440p, `3` = 4K |
| `frame_rate` | `30` | `60` for 60 fps in matches (on a computer, use with `resolution_scale = 1`) |
| `day_lighting` | `"original"` | `"daylight"` takes the orange tint out of day games (from the next match) |
| `aspect_ratio` | `"16:9"` | On a screen that isn't 16:9: `"ultrawide"` widens the camera (21:9, 32:9), `"fill"` crops to fill, `"stretch"` distorts to fill |
| `button_icons` | `"xbox"` | `"playstation"` shows Cross, Circle, Square, Triangle, L1, L2... in the game's prompts and menus |
| `mnk_mode` | `true` | Keyboard plays as player 1 |
| `online_name` | your user name | Online player name (the ONLINE screen saves it) |
| `online_host` | | The host's address you last joined |

Delete the file to get a fresh one with the defaults. For one run, any setting
can also be given on the command line, as `--name=value`.

### Ultrawide screens

The game itself draws a 16:9 picture, so by default a 21:9 or 32:9 screen gets
black bars at the sides. `aspect_ratio` decides what happens instead:

| `aspect_ratio` | On a 21:9 screen |
|---|---|
| `"16:9"` (default) | The picture as the game draws it, black bars at the sides. Nothing lost, nothing distorted. |
| `"ultrawide"` | **The camera itself is widened** to the screen's shape: you see more of the field at the sides, with nothing cropped and nothing distorted (on a 3440x1440 screen the horizontal field of view goes from 72.7 to 89.4 degrees). The menus and the scoreboard come out wider than on the console. On a 16:9 or narrower screen there is nothing to widen, so the settings menu doesn't offer it. |
| `"fill"` | The picture is scaled up until it fills the screen and the parts that no longer fit run off the top and the bottom. Nothing is stretched, but you see less, not more: about an eighth of the height goes off each edge, which crops the scoreboard and the pitch meter. On a 16:10 or 4:3 screen the sides are cropped instead. |
| `"stretch"` | The picture is stretched to the whole screen. Everything comes out too wide. |

`"ultrawide"` widens to the screen's measured shape, so the same setting is
right on a 2560x1080, a 3440x1440 or a 32:9 screen. `ultrawide_aspect` (not in
the settings menu) can fix a value for a screen whose shape can't be read.

Videos (the intro logos and trailer, award clips) always play at 16:9 with
black bars, whatever `aspect_ratio` says: they are flat 16:9 pictures, so
there is no camera to widen, and stretching or cropping would only distort
them.

It applies at once, so you can switch between them in the settings menu and
keep the one you like. `aspect_ratio` replaces the older `present_letterbox`; a
settings file that still has `present_letterbox = false` keeps stretching until
`aspect_ratio` is set.

## Steam Deck

Use the Steam Deck AppImage. It's the same game with defaults suited to the
Deck: 1x resolution (fills the screen), lighter settings, and the keyboard
turned off as a controller (Steam Input sends key presses).

1. In Desktop Mode, make a folder (e.g. `~/Games/TheBigs2`) and put the
   AppImage in it, ideally with your `.iso`.
2. *Add a Non-Steam Game to My Library*, pick the AppImage, switch to Game
   Mode and play. The setup screen works with the Deck's controls and
   touchscreen and can browse to an SD card.
3. Quit with **View + Menu held 2 seconds**, or EXIT GAME on the main menu.
   **View + Y held a second** opens the settings menu.
4. On the Deck OLED, set the refresh rate to **60 Hz** in the Quick Access
   performance menu, or motion judders.

It runs at 30 fps. With `frame_rate = 60` it holds 60 in gameplay and slows
down in transitions. The first minutes can stutter while shaders compile.
If it closes right away, run it from Konsole in Desktop Mode to see the error.

## Mac

The Mac build runs on Apple Silicon (M1 and newer). It is **experimental**:
it hasn't been played much yet. Reports are welcome.

1. Unzip `TheBigs2-macos-arm64.zip` and move **The Bigs 2** to
   *Applications* (or anywhere you like).
2. The app isn't notarized by Apple, so the first launch needs a right-click
   (or Control-click) on it, **Open**, then **Open** again. If macOS says it
   is damaged, run once in Terminal:
   `xattr -dr com.apple.quarantine "/Applications/The Bigs 2.app"`.
3. The setup screen asks for your `.iso`, extracts it once, and the game
   starts.

Settings, saves and the extracted game are in
`~/Library/Application Support/thebigs2`, logs in `~/Library/Logs/thebigs2`.
A `game/` folder next to the app is used instead of the extracted one.

It renders at 1x by default. On a fast Mac, try `resolution_scale = 2` with
`render_target_path_vulkan = "fsi"`; the log line `EDRAM path:` says at startup
whether your GPU can use `fsi` (without it, keep 1x). Quit with **F10**, EXIT
GAME, or **Back + Start** held 2 seconds on a controller.

## PlayStation 5

For jailbroken consoles, tested on a base PS5 with firmware 14.40. The download,
`TheBigs2-PS5.zip`, is part of the
**[latest release](https://github.com/mdomangue26/The-Bigs-2-Recompiled/releases/latest)**.

1. Extract `TheBigs2-PS5.zip` and copy the folder `PPSA99262` to
   `/data/homebrew/PPSA99262/` on the console (FTP).
2. Copy your game's extracted files (the folder with `default.xex`) to
   `/data/homebrew/PPSA99262/game/`.
3. Start it from the home screen, once your homebrew mounter shows it there.

It renders at 2x (2560x1440) with PlayStation buttons, and 60 fps in matches is
an option that works well at 2x. Hold **Create + Triangle** for a second for the
settings menu, or **Create + Options** for 2 seconds to quit. There is no online
play on the PS5 yet.

More on installing, the defaults and building it: [docs/PS5.md](docs/PS5.md).

## Editing players

The settings menu's **EDIT PLAYER** tab (LB / RB to get there) edits
the players:

1. Under **Show**, pick **By team** (then the team with left / right) or
   **All players A-Z**, and select a player with **A**.
2. Change their **power, contact, arm, glove and speed** (1 to 5 stars, 6 is
   legendary), their **special ability** (all of the game's, like *All HR's
   are No-Doubters*), and their four **pitches** (the A, B, X and Y pitches on
   the mound) with a rating each. **Restore original stats** undoes a
   player's edits. **B** goes back to the list.
3. **Save** (Start, or Ctrl+S). The changes apply from the next game, no
   restart needed (a game in progress keeps the old values).

The edits are saved in the game folder's `data/database/players.bcd`; the
first save keeps the game's own file as `players.bcd.orig` (copy it back to
undo everything). For online play, both players need the same edits.

The file layout came from a comment on the r/recomps post about this port;
the ability names come from the game's own data.

## Modding

To change more than player ratings (rosters, uniforms, faces, stadiums, audio,
game text and more), use
**[The Bigs 2 Editor](https://github.com/mdomangue26/The-Bigs2-Editor)**. Quit
the game, point the editor at your `game/data` folder, save, and start the game
again.

## Good to know

- **Windows** builds are cross-compiled on Linux.
- For smooth motion, use a 60 Hz or 120 Hz display mode, or VRR / G-Sync.
- After a crash or a black screen, check `logs/`. An old settings file from
  an earlier build can cause trouble; deleting it resets everything.

## Credits

- **[MatRanc](https://github.com/MatRanc)**: online play. They found how the
  game's lockstep netcode works and what it waits for from Xbox Live, and
  wrote the stand-in for it: the synthetic Live sign-in, matchmaking that
  points the joiner at the host, the Game Room, session and leave fixes, the
  one-PC port handling, the roster download skip, and the SDK's network fixes
  (WinSock socket options and errors on Linux and macOS, non-blocking
  sockets, XNet addresses, the Live notifications and the offline stats
  lookup). They also tested it across Linux, Windows and macOS. Their fork,
  with a launcher, macOS builds and the full research notes:
  [MatRanc/The-Bigs-2-Recompiled](https://github.com/MatRanc/The-Bigs-2-Recompiled);
  their SDK changes:
  [MatRanc/rexglue-sdk, branch `tb2-online`](https://github.com/MatRanc/rexglue-sdk/tree/tb2-online).
- **[kn1meR](https://github.com/kn1meR)**: modding. He made the original
  [The Bigs 2 Editor](https://github.com/kn1meR/The-Bigs2-Editor), which the
  editor linked under [Modding](#modding) is based on.
- **[mihawk-99](https://github.com/mihawk-99)**: the PS5 toolchain and graphics
  driver (PS5_PayloadSDK, PS5_Vulkan, PS5_VulkanTemplate).
- **[dragonscales123](https://github.com/dragonscales123)**: rexglue-sdk-PS5 and
  rebluePS5, which the PS5 version builds on.
- **[ReXGlue SDK](https://github.com/rexglue/rexglue-sdk)**: the static
  recompiler and runtime this port is built on (Xenia-derived).

## License

The port's own code is public domain ([Unlicense](LICENSE)). The game itself,
the fonts and the SDK keep their own terms; see [LICENSE](LICENSE).
