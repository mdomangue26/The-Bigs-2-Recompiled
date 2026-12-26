# The Bigs 2 on a jailbroken PlayStation 5

**Status: runs on a console, matches included.**

## Install

1. Download the PS5 zip from the
   [releases page](https://github.com/mdomangue26/The-Bigs-2-Recompiled/releases) and extract it.
2. Copy the title folder `PPSA99262` to `/data/homebrew/PPSA99262/` (FTP), and let your homebrew
   mounter show it on the home screen.
3. Copy your game's extracted files (the folder with `default.xex`, from your own Xbox 360 disc)
   to `/data/homebrew/PPSA99262/game/`. A disc image (`.iso`) in `/data/homebrew/PPSA99262/` also
   works, picked in the setup screen, but the console slows a title's writes to about 2 MB/s after
   the first 1.3 GB, so extracting it there takes long.

Everything the game writes is in the title's folder too, the only one the console lets it see:
saves, `thebigs2.toml` (settings), `logs/`, `cache/`, and `boot.txt`, which records the start and an
early crash. To update, copy the new files over the folder; don't delete it. Send `boot.txt` and the
newest log with a problem report.

## Defaults

- Renders at 2560x1440 (`resolution_scale = 2`). 3x (3840x2160) can be picked in Recomp Settings;
  it may not hold 30 fps.
- Matches run at the game's 30 fps. 60 (`frame_rate = 60`, or Recomp Settings) works well at 2x; it
  hasn't been tested at 3x.
- PlayStation button icons.
- Hold Create + Triangle for a second for Recomp Settings; Create + Options for 2 seconds to quit.
- Host render targets (`render_target_path_vulkan = "host"`). The desktop's `"fsi"` depends on the
  fragment shader interlock, which the console's driver has no tests of. A settings file from an
  earlier build is switched once.
- No online play for now: the main menu has no ONLINE entry.
- Recomp Settings, Achievements lists them all with what is unlocked.

## Build

On Linux, side by side in one folder: this repository,
[PS5_Vulkan and PS5_VulkanTemplate](https://github.com/mihawk-99), and this port's branch of the
ReXGlue SDK, [`thebigs2-ps5`](https://github.com/mdomangue26/rexglue-sdk/tree/thebigs2-ps5), in a
folder named `rexglue-sdk-PS5`:

```
git clone --recursive -b thebigs2-ps5 https://github.com/mdomangue26/rexglue-sdk.git rexglue-sdk-PS5
```

Build the payload SDK and `PS5_Vulkan/tools/build-radv.sh release`, build the
ReXGlue SDK for Linux (its `rexglue` generates the code), put your `default.xex` in `game/`, then:

```
ps5/build.sh
```

For your own artwork, put `icon0.local.png` (512x512), `pic0.local.dds` and `pic1.local.dds`
(3840x2160, from PS5_Vulkan's `tools/prepare-assets.sh`) in `ps5/sce_sys/`; git ignores them.

To have the game's shaders built while it first loads instead of as they first appear, give the
title a shader list from a play session on a PC (at 2x with host render targets, with this SDK) or a
PS5:

```
ps5/merge-shaders.py <cache>/shaders/shareable ps5/shader-seed.local
```

It holds shader code from the game, so git ignores it. A title copies each new list over its cache
once, on its next start.

The title contains code recompiled from the game. The game's own files aren't included: you need
your own disc.

## Credits

[PS5_PayloadSDK, PS5_Vulkan and PS5_VulkanTemplate](https://github.com/mihawk-99) (toolchain and
driver), [rexglue-sdk-PS5 and rebluePS5](https://github.com/dragonscales123) (the SDK port
this one's SDK branch is based on, and the title code this one is adapted from, BSD-3: `ps5/LICENSE.rebluePS5`).
