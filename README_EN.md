# Yamato & Mirage Blades for Dying Light

[简体中文](README.md) · [Download the full installer](https://github.com/Soul-Charge/dl1-dmc5-yamato/releases/latest) · [Watch the release video on YouTube](https://youtu.be/Q4R2bqV3jTg)

Bring Vergil’s Yamato, Mirage Blades and Devil Trigger gauge to **Dying Light 1** (Steam and Epic 1.55, Windows x64). Find the sword on the Tower roof, time your cuts and spend orbs to upgrade your moves.

## Install v0.10.0

1. Close the game and extract the entire installer ZIP from **Assets** on the release page.
2. Back up saves with `Backup_Saves.bat` on Steam or manually on Epic. Run `Install_Mod.bat` and check the folder containing `DyingLightGame.exe`. Choose your orb cost presets.
3. Play offline in single player with VAC Secure Game and invasions disabled.
4. On the Tower roof in the Slums, look for a white plastic chair facing the yellow crane. Press **F** by the sword on its left. Open **Esc → Yamato Upgrade**.

Use `Configure_Mod.bat` to adjust settings and `Uninstall_Mod.bat` to remove the mod. If a missing-script warning appears, exit without loading or saving and repair the affected installation.

## Interface language

The plugin recognizes supported Steam and Epic 1.55 DLL pairs and skips activation for mixed or unknown builds. Steam uses the game language set in Steam. Epic uses the game text language, falling back to the Windows display language while unavailable. Simplified and Traditional Chinese select the Simplified Chinese UI. Other languages use English. English is also the fallback while Steam is unavailable.

To override this, close the game, edit the existing `[UI]` section in `dmc5_yamato.ini` next to the game executable, then restart the game.

```ini
[UI]
Language=Auto
```

Choose `Auto`, `English` or `Chinese`. This affects the upgrade screen, prompts, warnings and optional F9 panel. Item names still follow the game's text language.

## Controls

| Input | Action |
| --- | --- |
| Tap left mouse | Draw and slash. Let the blade click into its sheath to recover DT. |
| Hold and release left mouse | Judgement Cut. Release on the flash to chain up to three Just Judgement Cuts. |
| Hold Shift | Lock on. Switch targets with middle mouse or Left Alt. |
| Shift + W + left mouse | Rapid Slash on the ground |
| Tap right mouse | Fire a Mirage Blade |
| Hold right mouse | Spiral Blades |
| Shift + W / S / S then W + right mouse | Blistering / Storm / Heavy Rain Blades |
| Hold Z with 10 full DT runes | Judgement Cut End. Release early to cancel. |
| Set a waypoint and hold X | Open a Spatial Portal after unlocking it under **Other** |

## Upgrades

Spend Red Orbs on Yamato and Mirage Blade damage, four blade skills and the portal. Purple Orbs expand DT from 3 to 10 runes. Blue Orbs add 30 max HP per level, up to 300. Check the preview before spending orbs.

Use **1–6** to choose a category, **Enter** to buy, **Backspace** to undo one purchase and **R** twice to reset all upgrades. Progress is stored in `mods\DMC5_Yamato\yamato_progression.ini`.

For local builds, see the [build commands in the Chinese README](README.md#本地完整复现构建流水线). Game assets are required separately.

## License and game assets

The [MIT License](LICENSE) covers this project's original source code, including the native plugin, build and installation scripts, and documentation.

This is a free, noncommercial fan mod. Techland, Capcom and the respective rights holders retain their rights to the trademarks, characters, models, textures, audio and other assets from *Dying Light* and *Devil May Cry 5*. The MIT License excludes these third-party materials, including those bundled with the installer.

To play, download the full `DL1-DMC5-Yamato-v*.zip` installer from [Releases](https://github.com/Soul-Charge/dl1-dmc5-yamato/releases/latest). GitHub's automatic `Source code` archives are for developers.
