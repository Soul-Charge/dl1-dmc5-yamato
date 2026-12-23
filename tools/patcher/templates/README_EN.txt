========================================================================
  Dying Light 1 x Devil May Cry 5: Vergil [Yamato & Mirage Blades] (v0.10.1)
========================================================================

[1. One-Click Installation & Lossless Coexistence]
1. Extract ALL files from the ZIP archive into a folder first.
2. Back up saves with Backup_Saves.bat on Steam or manually on Epic.
3. Close Dying Light completely and run Install_Mod.bat.
   - Choose your Red, Purple and Blue Orb cost presets.
   - Check the folder containing DyingLightGame.exe. The UI follows the Steam or Epic game language. To override it, edit Language under [UI]
     in dmc5_yamato.ini (Auto, English or Chinese), then restart the game.
   - Video: https://youtu.be/Q4R2bqV3jTg
   - Install HF Blades first, then Yamato. This order works with or without DLMM.
   - If an earlier installer overwrote HF Blades, keep DW\Data3.pak.backup-pre-yamato
     and rerun this installer. If no usable HF scripts or backup remain, restore HF Blades
     first and reinstall Yamato. If the warning persists, exit without loading or saving.
4. Play in Single-Player / Offline mode with VAC Secure Game & Be the Zombie disabled.

[2. How to Obtain & Save Compatibility]
- Tower Rooftop Shrine: Visit the Slums Tower Rooftop overlooking the mountains and yellow crane to find Vergil's
  white plastic chair with the sheathed Yamato leaning on its left side. Walk up, look at the sword, and press [F]
  to claim Yamato (chair/sword placement can be live-tuned anytime via [Shrine] in dmc5_yamato.ini).
- Legacy Yamato crafting/resonance blueprints have been retired and converted to hidden save-compatibility stubs.
- Existing saves with Yamato or old blueprint records load cleanly, and the plugin automatically purges legacy
  blueprint items on entry while preserving any Yamato blade you already own.

[3. Streamlined Iaido & Authentic DMC5 PC Controls (Native 1P PBR Scabbard)]
- LMB (Iaido Melee / Judgement Cut - zero vanilla swing/throw, true vanilla air gravity):
  * Tap LMB                  : IaiSlash (0.65x) - crisp single-draw iaido slash with native 1P PBR scabbard
                               sync; usable mid-air without artificial hover or lift.
  * Complete Noto Sheath     : Wait after any slash without canceling until the crisp sheath "click" to restore Purple DT!
  * Hold & Release LMB       : Charges in background during any slash (500ms threshold; <=70ms jump-start silent
                               pre-charge); release on the blue-white cross sheath flash for Normal JC (2.00x),
                               or within the golden window (68ms ground / 85ms air) for up to 3x Consecutive
                               Just Judgement Cuts (JJC #1/#2 5.00x, JJC #3 Finisher 5.60x -> 15.60x total)!
  * Shift + W + LMB (Ground) : Rapid Slash (1.00x) - high-speed dash with normalized multi-hit wakes; chainable into JC.

- Hold Left Shift (Hard Lock-On):
  * Projects DMC5's authentic ui1008 procedural ice-cyan Lock-On & Enemy HP ring on target chest
    (sharp outer rim + misty inner glow, dual-layer animated noise, clockwise double-needle crescent depletion,
    condense fade-in & vaporize fade-out; hides vanilla rectangular HP bar; Middle Mouse / Left Alt to switch targets).

- RMB (Mirage Blades - 5 Formations, 12-Tier Red Orb Scaling, Zero Action Interruption):
  * Tap RMB (0 DT, unlocked by default) : Single Mirage Blade (sticks into zombie until death/timeout, or 2.0s on walls)
  * Un-locked Hold RMB (1 DT, unlock)   : Spiral Blades (6 orbiting blades stagger & slice nearby zombies)
  * Shift + W + Hold RMB (1 DT, unlock) : Blistering Blades (8-blade symmetric over-shoulder rapid-fire volley)
  * Shift + S + Hold RMB (1 DT, unlock) : Storm Blades (6-blade ring around target -> launches zombie skyward in ragdoll!)
  * Shift + S->W + Hold RMB (1 DT)      : Heavy Rain Blades (17 blades rain from above, pinning enemies in place for 2.8s!)

[4. Independent Red/Purple Orb Progression & ESC Upgrade Menu]
- Independent Damage Sovereignty: Cancels vanilla Legend melee multipliers; defeating enemies awards Red Orbs
  (scaled 1.00x..12.00x by Survivor Level) and Demolishers drop Purple Orbs (saved in mods\DMC5_Yamato\yamato_progression.ini).
- Open the ESC pause menu and select [Yamato Upgrade] to:
  * Upgrade Yamato Body Damage across 12 tiers (30 .. 10,000) with live move-multiplier previews;
  * Upgrade Mirage Blade base damage across 12 tiers (3 .. 800) and unlock the 4 advanced 1-DT formations;
  * Spend Purple Orbs to expand the Vergil DT Gauge from 3 up to 10 runes (preset chosen at install/config, read-only in-game).

[5. Configuration]
Run Configure_Mod.bat (or edit dmc5_yamato.ini in your Dying Light folder) to customize the Purple Orb preset,
Lock-On ring theme, Iaido/JC damage multipliers (defaults 0.65 / 1.00 / 2.00 / 5.00 / 5.60; legacy INIs auto-migrate
untouched defaults while preserving user edits), JC charge threshold, initial DT runes, F9 menu, and SFX volume.
