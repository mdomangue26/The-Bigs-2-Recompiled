# Option B: your v1.7 with only the online play added

One commit on top of `dc2abf2`. The full explanation of both options is in
[FOR-MDOMANGUE26.md on main](../../blob/main/FOR-MDOMANGUE26.md).

No game files, mods, accounts or server addresses are included.

## What changed

Online play only: OpenJam accounts, friends, invitations, private messages,
chat rooms and voice, match relay, stats, leaderboards, stat card and the
abandon rule. ONLINE on the main menu goes straight to the game's online menu,
in place of the Host / Join screen. Joining by IP address still works through
`join=` in `config/openjam_online.ini`. The server is not part of this package.

| Files in `source/src` | Change |
|---|---|
| `openjam`, `relay`, `social`, `voice`, `voice_core`, `game_font` | New |
| `online`, `online_menu` | Replaced |
| `main.cpp`, `main_menu_entry.cpp`, `CMakeLists.txt` | A few lines to start the online parts |
| `frame_stats.cpp` | With the link up, the screens before the first pitch stay at 30 fps |

`README.md` and `docs/ONLINE.md` are updated to match.

Left out on purpose: the chosen player pictures, the native settings screens,
the extra OPTIONS menu entries, the first-start Gamertag screen and the other
menu and display changes.

## Build

v1.7 needs a newer SDK than before (its on-screen keyboard uses
`SetPromptFactory`). Built with
[mdomangue26/rexglue-sdk](https://github.com/mdomangue26/rexglue-sdk/tree/fix/stability-next),
branch `fix/stability-next`, commit `6e78aa33`, plus the patch in `sdk-patch/`.
Then follow `docs/BUILDING.md`.

## What has been tested

- Windows: compiles and links; starts and plays the intro video.

Not tested: the main menu, the on-screen keyboard, and anything online in this
tree (sign-in, matches, friends, voice, relay, stats). The same online code was
used in the full-changes tree (Pack A), where a relayed match over the internet
was completed; several of its later features were not tried in game there
either. Linux, Mac and PlayStation 5 were not built.
