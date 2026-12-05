========================================================================
  Dying Light 1 x Devil May Cry 5: Vergil [Yamato & Mirage Blades] (v0.2.1)
========================================================================

[1. One-Click Installation & Lossless Coexistence]
1. Extract ALL files from the ZIP archive into a folder first.
2. (Recommended) Run Backup_Saves.bat to back up your Steam 239140 save files.
3. Close Dying Light completely and run Install_Mod.bat.
   - 100% Coexistence-Safe: yamato_patcher.exe creates *.backup-pre-yamato snapshots
     and dynamically merges prior DLMM paks in mods\mods.ini (including MGRR HF Blades,
     HP Damage Numbers, Safezone Weapons, etc.). Running Uninstall_Mod.bat removes ONLY
     Yamato while leaving all your other mods untouched!
4. Play in Single-Player / Offline mode with VAC Secure Game & Be the Zombie disabled.

[2. How to Obtain & Save Compatibility]
- Tower Rooftop Shrine: Visit the Slums Tower Rooftop overlooking the mountains and yellow crane to find Vergil's
  white plastic chair with the sheathed Yamato leaning on its left side. Walk up, look at the sword, and press [F]
  to claim Yamato (chair/sword placement can be live-tuned anytime via [Shrine] in dmc5_yamato.ini).
- Legacy Yamato crafting/resonance blueprints have been retired and converted to hidden save-compatibility stubs.
- Existing saves with Yamato or old blueprint records load cleanly, and the plugin automatically purges legacy blueprint items on entry while preserving any Yamato blade you already own.

[3. Authentic DMC5 PC Controls]
- LMB (Melee / Judgement Cut):
  * Tap LMB               : Yamato Iai 3-hit combo (pause briefly for Combo C follow-up)
  * Complete Noto Sheath  : Wait after any slash without canceling until the crisp sheath "click" to restore Purple DT!
  * Hold & Release LMB    : Charges in background during any slash; release on the blue-white cross sheath flash
                            (68ms ground / 85ms air) for up to 3x Consecutive Just Judgement Cuts!
  * Shift + W + LMB       : Rapid Slash (high-speed dash through enemies)
  * Shift + S + LMB       : Upper Slash (launches zombie straight up; hold LMB to rise with them!)
  * Shift + S -> W + LMB  : Void Slash (spatial shatter + time-slow gather)

- Hold Left Shift (Hard Lock-On):
  * Projects DMC5's authentic ui1008 procedural ice-cyan Lock-On & Enemy HP ring on target chest
    (sharp outer rim + misty inner glow, dual-layer animated noise, clockwise double-needle crescent depletion,
    condense fade-in & vaporize fade-out; hides vanilla rectangular HP bar; Middle Mouse / Left Alt to switch targets).

- RMB (Mirage Blades - 5 Formations, Fixed Damage, Zero Action Interruption):
  * Tap RMB (0 DT)                     : Single Mirage Blade (sticks into zombie until death/timeout, or 2.0s on walls)
  * Un-locked Hold RMB (1 DT Rune)     : Spiral Blades (6 orbiting blades stagger & slice nearby zombies)
  * Shift + W + Hold RMB (1 DT Rune)   : Blistering Blades (7-blade over-shoulder rapid-fire volley)
  * Shift + S + Hold RMB (1 DT Rune)   : Storm Blades (6-blade ring around target -> launches zombie skyward in ragdoll!)
  * Shift + S->W + Hold RMB (1 DT Rune): Heavy Rain Blades (17 blades rain from above, pinning enemies in place for 2.8s!)

[4. Configuration]
Run Configure_Mod.bat (or edit dmc5_yamato.ini in your Dying Light folder) to customize Lock-On ring colors,
Mirage Blade fixed damage, Just Judgement Cut window tolerance, initial DT runes, and SFX volume.
