# Vitacraft HandItems

**HandItems: your first-person arm with every item in Minecraft: PlayStation Vita Edition.**

A taiHEN plugin for **Minecraft: PlayStation Vita Edition** that shows your arm holding items in first person. The base game only shows it for maps.

- The arm is drawn for **every held item**: tools and weapons, flat items (torches, food, sticks...) and blocks. Each style has its own tuned position, in either hand.
- It follows **every item animation**: swinging, switching items, sword blocking, eating, drinking, aiming a trident and drawing a bow.
- Drawing a bow shows **both arms**. One holds the bow, and the other pulls the string back as you draw.
- Your shoulder stays anchored below the screen. Only your fist follows the item, and the arm pivots from the shoulder to reach it.
- **No game files are changed.** The plugin only patches the game in memory while it runs. Remove it and the game is exactly as it was.

## Requirements

- A PS Vita / PS TV running HENkaku or Ensō with taiHEN (standard on any hacked Vita).
- **Minecraft: PlayStation Vita Edition, US (`PCSE00491`) with the latest update installed.**

At startup the plugin checks it's running on exactly this version: module `Minecraft_Client`, NID `0x50974E2C`, plus the code it hooks. On any other version or region it does nothing, so it can't crash or damage a game it wasn't built for.

### Other regions (EU, Japan): try it, no promises

The plugin was only built and tested on the US release. You're welcome to try it on another region's copy:

1. In `config.txt`, put your copy's game ID in place of `PCSE00491`. You can find it in VitaShell as the name of the game's folder in `ux0:app/`. Keep the `ur0:tai/handitems.suprx` line under it.
2. Restart the Vita and load a world.

If your region's game file is identical to the US one, which can happen when every region is on the same final update, the arm will show up. If it's different, the safety check keeps the plugin switched off and the game plays normally. Either way, nothing is changed or damaged.

If it doesn't work on your region and you'd like it to, open an issue. A port needs that region's decrypted `eboot.bin`, which you can make from your own copy with FAGDec.

## Downloads

Get them from the [Releases](../../releases) page. There are two builds, both named `handitems.suprx`:

| Build | For |
|---|---|
| **v6.1** (recommended) | Normal play. Uses the built-in positions, or the ones you saved. Never touches your buttons. |
| **v6** (adjust mode) | Tuning arm positions in-game. Switch to v6.1 once you're happy with them. |

## Install

1. Copy `handitems.suprx` to `ur0:tai/` using VitaShell.
2. Open `ur0:tai/config.txt` (in VitaShell, press △ and choose *Open in text editor*). Add these lines at the **very bottom**. They must **not** go under `*KERNEL`:
   ```
   *PCSE00491
   ur0:tai/handitems.suprx
   ```
   If your plugins live in `ux0:tai/` instead, use that folder and path.
3. Restart the Vita (hold Power → Restart).

**Uninstall:** delete those two lines and restart.

## Adjusting the arm (v6 build)

Hold an item of the style you want to change in your main hand, then hold **SELECT** and press **START** to turn adjust mode on. While it's on, the game ignores your buttons. That includes not walking away from a spider, so pick a safe spot.

| Button | Action |
|---|---|
| D-pad | Move the arm left / right / up / down |
| L / R (or ○ / ×) | Move it further away / closer |
| Hold □ + D-pad | Turn (left/right) and tilt (up/down) |
| Hold □ + L / R (or ○ / ×) | Roll |
| △ | Reset this style to its default |
| SELECT + START | Leave adjust mode and save |

- **What gets edited:** changes apply only to the style you're holding (tools, flat items or blocks). The off hand mirrors the main hand.
- **Bow string arm:** with a bow, L and R still reach the game, so you can hold the bow drawn while you adjust. While it's drawn, adjust mode edits the string-pulling arm. Use ○ / × instead of L / R.

Positions are saved to `ux0:data/handitems.txt`, one line per style: tools, flat, blocks, bow string arm. Each line has `x y z` in 1/1000 units, then `tilt turn roll` in 1/10 degrees. v6.1 reads the same file, and you can also edit it by hand.

## Building from source

1. Install [VitaSDK](https://vitasdk.org/). It's expected at `C:\vitasdk`, or set `VITASDK`.
2. Run the build script:
   ```powershell
   .\build.ps1            # v6, with adjust mode
   .\build.ps1 -NoAdjust  # v6.1, without adjust mode or button hooks
   ```
   The output is `build\handitems.suprx`.

Notes:
- Compile with `-std=gnu17`.
- The plugin calls the original game function through a typed pointer instead of `TAI_CONTINUE`. The stock macro calls without a prototype, which would promote the float arguments to doubles and corrupt them.

## How it works

The plugin hooks the game's first-person "render arm with item" function. Before the item is drawn, it calls the game's own bare-arm renderer, the one used for the empty hand and the one-handed map. The arm's transform is built so that:

- the fist follows the game's own item motion for the current animation, copied from the game's code;
- the shoulder stays anchored, and the arm turns from the shoulder to reach the fist;
- for long reaches, the arm slides forward only until its shoulder end would come into view, then stretches slightly for the rest.

The holding style comes from the same test the game's item renderer uses to decide between a flat sprite and a 3D block. Tools are recognized by their item class.

## License

MIT. See [LICENSE](LICENSE).

## Disclaimer

This is an unofficial fan project. It's not affiliated with or endorsed by Mojang, Microsoft or Sony. Minecraft is a trademark of Mojang Synergies AB. No game code or assets are included. You need your own copy of the game.
