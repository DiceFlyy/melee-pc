# Changes in this version

What this version adds on top of melee-pc `0fb0af3` ("Add regression checks
for 64-bit game state field access"). The [status table](README.md#status)
stays the single source of truth for what works.

## New

- **Ultrawide 21:9.** Aspect ratio, in the launcher settings and the F1 menu,
  has a new choice: Ultrawide 21:9. It fills a 21:9 screen such as 3440x1440.
  Windows from 64:27 (2560x1080) to 12:5 (3840x1600) are filled exactly; a
  narrower window gets 64:27 and a wider one 12:5. The choices step through
  Original (73:60), Widescreen 16:9, Ultrawide 21:9 and Auto (window aspect).
  `launcher.cfg` stores Ultrawide as `widescreen 3`.
- **Wide menus.** The main menu and its sub-menus, character select, stage
  select, the trophy collection and the prize screen now widen too, up to
  12:5. Character select stretches the ends of its frame and top bar out to
  the edges of the screen. Results, cutscenes, the title screen and the
  screens between one-player fights keep the original shape.
- **Frame interpolation.** Smoother motion on displays faster than 60 Hz. The
  game still runs at 60 ticks a second: extra frames drawn in between blend
  every model and camera from one tick toward the next, and the game state
  is put back after each one. On by default; the setting is Frame
  interpolation, in the launcher and the F1 menu. The newest tick reaches
  the screen up to one tick later. Off in online play unless
  `MELEE_INTERP=1`, and not available on phones or in the browser.

## Fixes for wide screens

- Fighters in the extra width at either side are drawn. The original 4:3
  visibility test hid them there and showed their off-screen bubble instead;
  the bubble now appears only once a fighter leaves the wide picture.
- One-player modes: the VS splash before each fight shows the same part of
  the picture at any aspect, and the stage-clear backdrop fills the screen
  instead of shrinking into the centre.
- Particle streaks and billboards are angled as on the console instead of
  being skewed by the wider picture.
- The Wide HUD is laid out for the aspect each scene settles at, not for the
  picture the scene before left on screen. Its setting now reads "Wide
  (screen edges)", where it anchors at any aspect.
- Online play: a rollback no longer brings back the aspect setting from
  before a change.

## For testing

- `MELEE_BOOT_SCENE=sss` starts on Training's stage select.
- `MELEE_TEST_WIDTH` and `MELEE_TEST_HEIGHT` set the size a windowed start
  opens at.
- `MELEE_INTERP=0|1` overrides the interpolation setting;
  `MELEE_INTERP_HZ=<hz>` and `MELEE_INTERP_DEBUG=1` are listed in
  [docs/debugging.md](docs/debugging.md#diagnostic-environment-variables).
- `MELEE_CLASSIC_STAGE_OVERRIDE` and `MELEE_CLASSIC_TEAM` also apply with
  `MELEE_BOOT_SCENE=classic`.
- Smoke test: a new `stage-select` case.
- Unit tests:
  - `test_vtxstretch` (new) checks the character select stretch against an
    independent reference: which vertices move, by how much, and that
    nothing else changes.
  - `test_widescreen` covers Ultrawide 21:9, the menu limits and when
    character select is stretched.
  - `test_vtxarray` builds again (a missing import and two missing symbols)
    and is registered with CTest.
  - `test_sim_prefs` classifies the new display-only call sites.
  - `test_launcher` follows the new settings row.

## Known limits

- Character select fits its frame each time it is built: on entry, and on
  return from the Rules or Name Entry screens. Widening past 16:9 while it
  is open takes effect from the next of those.
- Tilting the character select camera with the C-stick, from any port, brings
  the stretched frame ends back into view, as the unstretched ends do at
  16:9.
- The title screen stays 4:3.
- Frame interpolation: a replay comparison showing that a match plays out
  exactly the same with it on is still pending, because the test replay
  also diverged with interpolation off.
