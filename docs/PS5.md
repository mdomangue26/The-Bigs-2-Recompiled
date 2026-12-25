# The Bigs 2 on a jailbroken PlayStation 5

**Status: builds, not yet run on a console.**

## Install

1. Copy the title folder `PPSA99262` to `/data/homebrew/PPSA99262/` (FTP), and let your homebrew
   mounter show it on the home screen.
2. Give it the game, from your own Xbox 360 disc. Either
   - put the disc image (`.iso`) in `/data/thebigs2/` or on a USB drive and pick it in the setup
     screen, or
   - copy the extracted files (the folder with `default.xex`) to `/data/thebigs2/game/`.

Everything the game writes is in `/data/thebigs2/`, so an update of the title leaves it alone:
saves, `thebigs2.toml` (settings), `logs/`, `cache/`, and `boot.txt`, which records the start and an
early crash. Send `boot.txt` and the newest log with a problem report.

## Defaults

- Renders at 2560x1440 (`resolution_scale = 2`). 3x (3840x2160) can be picked in Recomp Settings;
  it may not hold 30 fps.
- PlayStation button icons.
- Hold Create + Triangle for a second for Recomp Settings; Create + Options for 2 seconds to quit.
- If the picture is wrong or the game stops when a match starts, try
  `render_target_path_vulkan = "host"` in `thebigs2.toml`.

## Build

On Linux, side by side in one folder: this repository, `rexglue-sdk-PS5`, `PS5_Vulkan` and
`PS5_VulkanTemplate`. Build the payload SDK and `PS5_Vulkan/tools/build-radv.sh release`, build the
ReXGlue SDK for Linux (its `rexglue` generates the code), put your `default.xex` in `game/`, then:

```
ps5/build.sh
```

For your own artwork, put `icon0.local.png` (512x512), `pic0.local.dds` and `pic1.local.dds`
(3840x2160, from PS5_Vulkan's `tools/prepare-assets.sh`) in `ps5/sce_sys/`; git ignores them.

The title contains code recompiled from the game: don't share a build without the rights to it.

## Credits

[PS5_PayloadSDK, PS5_Vulkan and PS5_VulkanTemplate](https://github.com/mihawk-99) (toolchain and
driver), [rexglue-sdk-PS5 and rebluePS5](https://github.com/dragonscales123) (SDK port and the title
code this one is adapted from, BSD-3: `ps5/LICENSE.rebluePS5`).
