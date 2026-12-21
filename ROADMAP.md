# Roadmap: Mod loader

What we are working on, what comes next, and where you can help.

Updated: 2026-12-21

Dungeon Settlers Modded is made of three repos. Each item below is listed once, in the repo that does the work:

- **Mod loader** (this repo): the app, the Mods window, the Load Campaign list and its filters, which mods each world uses, the parts that every mod window shares (moving, the "-" and "+" size buttons), the installers and their downloads.
- **Multiplayer mod** ([ds_multiplayer](https://github.com/AmfiLogos/ds_multiplayer), [its roadmap](https://github.com/AmfiLogos/ds_multiplayer/blob/main/ROADMAP.md)): playing together, the Multiplayer page, the chat, the Foreign Expedition hub and PvP.
- **Units Laboratory** ([ds_custommodes](https://github.com/AmfiLogos/ds_custommodes), [its roadmap](https://github.com/AmfiLogos/ds_custommodes/blob/main/ROADMAP.md)): My Units, the Unit Builder, the Wiki Build Gallery, Test Fights and the DPS Check.

## Now

- Nothing is being built right now. New items come here when work starts.

## Next

- Nothing is planned yet.

## Later / ideas

- **Pick your game version.** A list of game versions that the mods work with, so you can choose which version to play.
- **A "Local" tag on mods.** The loader finds out by itself if a mod only changes your screen ("Local", never blocks joining a friend) or if every player needs it.
- **Save tags.** "Vanilla+" for mods after which the plain game can still play your save, and "Mod-dependent save" for mods that the save needs. Before you first load a save with a mod of the second kind, the loader makes a backup copy.
- **A tidier Load list.** Your worlds, multiplayer copies, PvP and Expedition maps and plain game saves in clear groups.
- **A check of the installed files after an install**, with a clear message when a file is wrong.

## Done

- **v0.1.42 (2026-12-21).** Full Windows support for Update 4 (`DS_B.0.4.41`, Steam build `27498443`) alongside `DS_B.0.4.29` (`25846389`), verified live on Windows and Mac <-> Windows cross-play: updated Windows loader, fastboot, event fallback, and 8-mod Update 4 installer/zip kit; Hell difficulty 0.1.10 (Windows Update 4 code patches and table delta); ZET-U Mod Suite 0.1.7 (Windows Update 4 Expedition Plan `(8/8)` count header fix without hook collisions); Multiplayer 0.1.36 (Windows Update 4 port + Load Campaign `DASText` Multiplayer tag / Remove Tag fix); Units Laboratory 0.1.56 (fixed Windows Update 4 startup crash via lazy game-version lookup); loader `DASText._text` sync.
- **v0.1.41 (2026-12-21).** Fixed the auto-updater silently downgrading kit-bundled minor mod bumps (restoring Weapon skill slot 0.3.0 on Update 4) and bundled Units Laboratory 0.1.55 (Inscriptions tab now filters Extra Skill Trees by rarity/kind/search and shows Selected Inscriptions at the top with one-click removal).
- **0.1.40 (2026-12-20).** Units Laboratory 0.1.54 (Update 4 Unit Builder options, natural sub-trees, live wiki cache fix, `EquipBypassList`, Gallery sub-trees), Multiplayer 0.1.35 (Update 4 ranching/capture orders, synced Update 4 tables, hover-gated tooltips), Live building HP 0.1.3, Multi-unit view 0.1.5, and mod loader backend cleanup (0 warnings, cached lookups, shared `dsl_util`, faster builds, newest-2 retention).

- **v0.1.39 (2026-12-20).** Weapon skill slot 0.3.0 restored to its original dedicated 5th weapon-skill slot design so all 4 regular quick slots stay free for other skills while saves remain vanilla-compatible.
- **v0.1.38 (2026-12-19).** Removed Global cooldown fix (`gcd-cdr`) and Sound settings fix (`sound-fix`) from the bundled Mac kit because Update 4 fixes both natively (keeping Live building HP), added seamless `worlds.json` loading for worlds that previously listed them, and hid obsolete bug-fix mods from the Mods window's Fixes tab.
- **v0.1.37 (2026-12-19).** Mac support for Update 4 on the main Steam branch (`DS_B.0.4.41`, build `27498443`) alongside `27316807` and `25846389`, including updated bundled mods, Multiplayer 0.1.34, and Units Laboratory 0.1.53.
- **v0.1.36 (2026-12-11).** Added an off-by-default "Unlock Devastation" switch under Global settings in the Mods window.
- **v0.1.35 (2026-12-11).** ZET-U Mod Suite 0.1.5 fixes the Update 4 Beta Expedition Plan `(8/8)` count header and keeps 5-to-8-unit panels clear of the new Combat Log and quest list. Multi-unit view 0.1.3 switches HUD lookups to the loader's cached view service for zero scene searches.
- **v0.1.34 (2026-12-11).** Mac dual-build support for Update 4 Beta (`DS_B.0.4.38`, build `27316807`) alongside `DS_B.0.4.29` (`25846389`), automatic build switching, updated bundled mods, Multiplayer 0.1.33, and Units Laboratory 0.1.52.
- **v0.1.33 (2026-12-07).** Crash and bug reports switched to `crashrep.dungeonsettlers.wiki`. Windows accented user names work for auto-updates, mod installs, pack imports and Hell difficulty. Long sessions with 64+ saves keep worlds in their folder. Steam Cloud backup, multi-mod rollback, Mod Pack import naming, privacy scrubbing and bundled mod stability fixes. Units Laboratory 0.1.51 and Multiplayer 0.1.32.
- **v0.1.32 (2026-11-02).** Share your mods with friends: a short code they import as a group, with the missing mods downloaded from the official releases. Switching a mod on also switches on the mods it needs. A mod made for another game version, or one whose needed mod cannot start, is turned off at the start and the Mods window says why. Two failed starts in a row open the Mods window by itself. Units Laboratory 0.1.50 and Multiplayer 0.1.31.
- **v0.1.31 (2026-11-02).** You pick the size keys yourself, and they size only the mod window on top under the mouse. "Save current layout" keeps the sizes only. The Mods window shows what each mod changes and who needs it. Weapon skill slot 0.2.0 changes only your own screen. Mods can let the loader tell them when something happens in the game.
- **v0.1.30 (2026-11-02).** The "-" and "+" size buttons show only while the mouse is over the window, stay under the mouse when you click them, and have keys (Ctrl and "-" / "="). "Global settings" in the Mods window saves or resets where every mod window is. A right-drag moves only the window on top. Folding a section no longer resizes a window. Load Campaign shows your solo worlds first. Two mods can change the same game function. Hover cards open next to what you point at. Units Laboratory can open your units in the wiki's Character Builder.
- **v0.1.29 (2026-10-26).** Smoother game on the title screen, on the loading screen and in your worlds. VSync stays off when you turn it off. Mods can give their panels "-" and "+" size buttons. Worlds that mods make for themselves stay out of the Load list and the Steam Cloud backup.
- **v0.1.28 (2026-10-25).** Escape and the game's red X close the mod windows, and they follow the game's UI Scale. Load Campaign filters have a Solo box and two groups. New fix: Live building HP. After an update, a "What's new" window shows once.
- **v0.1.27 (2026-10-25).** Load Campaign is one list in the game's own order. Hell difficulty is always loaded, with no restart. New mod: Locked Slots.
- **v0.1.26 (2026-10-25).** A Fixes tab in the Mods window, with fixes that are on in all worlds.
- **v0.1.23 to v0.1.25 (2026-10-24).** Load Campaign filters and "Latest save only". The loader windows use the game's text look. Mac: one "Dungeon Settlers Modded" in the Dock and Spotlight, and updates keep the app where it is. New mods: Sound settings fix, Multi-unit view, Weapon skill slot.
- **v0.1.22 (2026-10-21).** Every mod window was checked in four languages, at five window sizes and at UI Scale 1.5, and now fits inside the game window.
- **v0.1.21 (2026-10-21).** A "Download update" button. The game's Bug Report button opens our report window. Your tutorial progress comes over from the normal game.
- **Earlier.** Mods are saved per world, a hover card lists all the mods of a world, one download per mod, a Mac .dmg and a Windows installer, plainer text. Every version is in the [CHANGELOG](CHANGELOG.md).

## Needs help / testing

Have you tried one of these? Please open an issue and tell us what happened.

- **A real Windows PC.** The Windows install, the Mods window and our mods were only tested in a test setup on a Mac.
- **Steam on Windows.** Nobody has tested the Windows version with a real Steam install yet.
- **Windows: a user name with accents.** Test on a real PC with a user name that has accents (for example José). Under Wine the game fails to load some of its own files from such a folder; we need to know if real Windows does the same.

## Known issues

- **Mac asks you to allow the app the first time.** The app is not signed with an Apple developer ID, so you need to right-click it and click Open, or click "Open Anyway" in System Settings.
- **BepInEx mods and MelonLoader mods cannot be on together.** Both start .NET inside the game. If you try, the Mods window refuses the second kind and tells you why.
- **Extended Hotbar refuses to start on Mac.** That mod runs its own check, and we leave it as it is.
