# SW-GummiMods

Mods for **Oddworld: Stranger's Wrath HD** on Steam: controller support, a frame rate limit that works, smoother edges, sharper shadows and reflections, and fixes for the Giant Sleg and for swaying plants. They are plugins for [SWSE, the Stranger's Wrath Script Extender](https://github.com/JohnsonMichaels/OddWorld-Strangers-Wrath-Script-Extender), which you need to install first (version 1.1 or later).

**[Download the mods](../../releases/latest)**

| Mod | What it does | State |
|---|---|---|
| **Gamepad** 0.8 | Proper controller support: analog walking, separate triggers, vibration, gyro and trackpad aiming, and your controller's buttons in the tutorials | Beta |
| **Framecap** 1.0 | A frame rate limit that works. The game ignores the launcher's own setting, and misbehaves far above 60 fps | Beta |
| **SMAA** 1.2 | Smoother edges than the game's FXAA, without softening the HUD or text | Beta |
| **NoBlur** 1.1 | Turns off distance blur and the trails lamps leave when you turn | Beta |
| **Shadows** 1.4 | Sharper shadows and water reflections: the game draws both at 512 x 512, this raises them to up to 4096. Also steadies shadows on slanted surfaces | Beta |
| **Model Fix** 1.1 | The Giant Sleg in one piece. The PC version folds and stretches it; this repairs how its bones reach the graphics card | Beta |
| **Foliage Fix** 2.0 | For SWSE's own `foliage` feature: plants sway about their roots, and walls, characters and the sky stay put | Beta |

So far these have been played on one PC only: Windows, an RTX 5080 and the 2026 Steam Controller. Reports from other PCs and controllers are very welcome in [Issues](../../issues).

## Install

1. Install [SWSE](https://github.com/JohnsonMichaels/OddWorld-Strangers-Wrath-Script-Extender) and start the game once.
2. Close the game and unzip a mod into the `SWSEMods` folder in your game folder. You should end up with, for example, `SWSEMods\SWSE Gamepad\mod.json`.
3. Start the game, open the console with `~` and switch the mod on. SWSE remembers it.

| Mod | Type this |
|---|---|
| Gamepad | `features gamepad on` |
| Framecap | `features framecap on` |
| SMAA | `features smaa on` |
| NoBlur | `features noblur on` |
| Shadows | `features shadows on`, then `shadows res 2048` (or 1024, 4096) |
| Model Fix | `features modelfix on` |
| Foliage Fix | `features foliagefix on`, then `features foliage on` |

**For Gamepad, also set Controls to "Keyboard + Mouse" in the game's launcher.** Otherwise the game's own controller code runs as well, constant firing included.

To remove a mod, switch it off (`features gamepad off`), close the game and delete its folder. Each mod has a README with its commands and settings.

## Good to know

- **Gamepad:** tutorial buttons are drawn as icons in the English version of the game. Layouts for Xbox, PlayStation, Switch Pro and Steam Deck controllers are included but have not been tried on the real thing.
- **SMAA:** turns the game's FXAA off while it runs. It cannot stop thin, distant things from shimmering as you move.
- **Shadows:** the size you type lasts for the session; put `res = 2048` in `shadows.txt` to keep it. Shadows and reflections share a texture in the game, so one size serves both. `shadows 6` if shadows still flicker in stripes, `shadows 1.5` if they come loose from feet.
- **Holes in walls, flickering characters or a flickering sky with SWSE's `foliage` on?** That is SWSE 1.1.1 changing programs it should leave alone. Foliage Fix cures it; `features foliage off` does too.
- **Frame rate:** the game ignores its own `maxfps`. Framecap starts at 60; `framecap 120` has worked in play so far, but the developers capped at 100 because Stranger can get stuck at high rates. If he does, go lower.

![The same edges without anti-aliasing, with SMAA, and as they should ideally look](images/smaa-compare.png)

*A test drawing, not the game: no anti-aliasing, SMAA, and the ideal result.*

## Safety

The mods change values and pointers in memory while the game runs, never the game's files, its code or your saves. No game files are included here. NoBlur edits one line in SWSE's own `graphics.txt`; its README says which.

## Build it yourself

`./build.sh` builds everything with MinGW-w64 for 32-bit Windows, on Linux or in WSL. It downloads SWSE's plugin header the first time.

## Credits

- SWSE and its plugin system: [JohnsonMichaels](https://github.com/JohnsonMichaels)
- SMAA: Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez
- The mods were made with Claude, Anthropic's AI, and tested in the game by a player.

The code is under the [MIT licence](LICENSE); SMAA has [its own](src/smaa/SMAA-LICENSE.txt). This is an unofficial fan project, not connected to Oddworld Inhabitants.
