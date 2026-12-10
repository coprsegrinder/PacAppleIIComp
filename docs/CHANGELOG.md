# Changelog

## 2026-12-10
* Statistics page (G9): pause menu > STATISTICS shows nine lifetime totals (games, play time, high score, wafers, power pills, ghosts eaten, deaths, most lives held, longest game) and the ghosts eaten by colour. Counted from the ticks of real games (not the demo), kept in achievements.ini, all zero when there is no file; Reset Progress leaves them alone. Play time is the game's own clock.

## 2026-12-09
* Menu standard (the same in all five ports): the main menu reads Resume, Graphics Options, Sound, Controls, Achievements, Restore Defaults, Quit Game (Sound moved up, "Graphics Settings" became "Graphics Options"); the question pages (Restore Defaults, Quit Game, Reset Achievements) offer NO first (selected) then YES; Sound reads MASTER VOLUME / MUTE; values show as "< value >".
* Controls page layout (the same in all five ports): DEVICE row (Left/Right browse Keyboard, Xbox, PlayStation), the bindings of that device, CHANGE BINDINGS directly under the list (was CHANGE KEYS, last), then Vibration, Light Bar and Back. On a pad CHANGE BINDINGS reads "KEYBOARD ONLY" and Up/Down skip it.
* Change keys (C3): pause menu > CONTROLS > CHANGE BINDINGS gives each direction (up, down, left, right) two keys of the player's choice; the usual keys are the four arrows. Left / Right choose the place, Enter waits for a key, Delete empties it, Esc cancels; a key another direction has changes places with it; Esc, Enter, Space, Backspace, Delete, Shift, Ctrl, Alt, the F keys and the digits keep their jobs. A key given to a direction sends the original's own keystroke (A up, Z down, Ctrl-H left, Ctrl-U right) and its letter is not typed to the game. The original's own keys A, Z, Ctrl-H and Ctrl-U keep working as typed. Kept in settings.ini as key_up, key_up2 ... key_right2 (written only once a key was changed); Restore Defaults leaves them; "RESET THE KEYS" puts the arrows back. Pad buttons are not changeable.
* Resolution list (P2): the Resolution row now has the same 20 window sizes, in the same order, as the other ports (4:3, 16:9, 16:10, 21:9); every size keeps the 280 by 192 picture an exact whole-number block (the saved size of an old list still loads, shown as a window of its own size).
* Window Borders removed: the Graphics Options row WINDOW BORDERS, the F8 key and the `window_borders` setting are gone; the window always has its title bar and frame (an old `window_borders` line in the settings file is ignored).
* Frame counter (P11): pause menu > Graphics Options > FRAME COUNTER (the first row; off by default, settings key `frame_counter`): a small box at the top left of the picture says how many pictures are shown each second. Restore Defaults turns it off.
* Restore Defaults: pause menu > RESTORE DEFAULTS puts every setting back to its first-start value (display mode, window borders, background, colour mode, CRT filter, light bar, vibration, pause when left, volume, mute). It asks first, CANCEL selected, like Quit Game. The window's size and place, the desktop artwork's window and the achievements are not touched. The frame-rate options stay removed.
* Vibration reads Off / Light / Heavy (Medium is gone; Low and High were renamed) and the light bar reads Off / On (it no longer has brightness levels), as in the other four ports. The older words in a settings file still load: medium and high mean Heavy, low means Light; light, medium, heavy, low and high of the light bar mean On. The defaults are Heavy and On.
* Sound: pause menu > SOUND with VOLUME (0 to 100 % in tenths, 100 by default) and MUTE. F9 is the same mute and it is now saved (settings keys `volume`, `mute`).
* Automatic pause: the pause menu opens when another program comes to the front (Graphics Settings > PAUSE WHEN LEFT, on by default, settings key `pause_on_focus_loss`) and when the controller is pulled out. Only while a game is running.

## 2026-11-10
* TASK-034-LIGHTBAR fix (user's test on real pads): the light for a catch showed the wrong ghost's colour when several ghosts were on Pac-Man (nearest ghost, lowest number on a tie): now the ghost whose contact test caught him (`GameCore::caughtBy`); the last catch flashes the catcher's colour before the fade. Test added.
* TASK-034-LIGHTBAR: light bar and player LEDs of the DualShock 4 and DualSense in the game's own Apple II colours (white in play, blue while the ghosts are blue, flashes in the ghost's colour when one is eaten or catches Pac-Man, blue and white at a level end; the LEDs show the lives); Pause menu > Controls > LIGHT BAR Off / Low / Medium / High, settings key `lightbar`; the pad gets its own light back; Native Black & White gives phosphor shades. `src/app/lightbar.h`, `GamepadHub::light*`, output reports with the light's valid flags (docs/MODERNIZATION.md). Hardware not tried.
* TASK-034-FREEZE: the ghost-eaten freeze run for real with eyes ghosts: six passes of `$805D` give every eyes ghost twelve full steps (move, drawing, shared timer); new recording GH1 (tools/record_eatchain.py: 15 ghosts eaten, 5 with other ghosts eyes; ghost RAM and cycles by record_ghost_ram.py, calls and pages by record_tick_calls.py GH1), 7,918 ticks equal to the cycle, states, draw calls and 800 pages equal. Also fixed: the score image is drawn with the `$1E` the eaten ghost left (not 1), a ghost's image is chosen by its own step's flags and timer (period ending mid-loop, timer added after the eaten ghost's draw), an item test outside the map costs 82 cycles, and the catch feeds of the tests clear the in-house flag of a ghost stepping off the door.

## 2026-11-09
* TASK-034-TIMING-3: the last differing ordinary tick closed (T00 tick 1204, a ghost-eaten tick, 1 cycle): the freeze ends with Pac-Man's draw prologue `$79A4`, whose path depends on his mouth phase `$66 & 3` (33 / 47 / 50 / 48 cycles, read on the oracle in four ghost-eaten ticks); the constant had phase 1's path. Now counted by path (`cost79A4`); all 29,494 ordinary ticks of the 41 recordings equal the oracle to the cycle.
* TASK-034-TIMING-2: the moving ticks exact: the fitted logic cost is replaced by the cycles of the paths the transliterated routines take (cycles.h, tools/block_costs.py); all 29,494 ordinary ticks of the 41 logic recordings equal the oracle to the cycle, every call of the ghost routine equal, the attract turn after a game equal to the cycle in 4 of 5 runs. Open: the ghost-eaten, caught and level-end ticks stay measured constants.
* TASK-034-TIMING: the tick cost set against the oracle tick by tick (paddle game and keyboard games A-D): ticks that draw nothing exact (8,314 of 8,314), whole runs within -0.14 % .. +0.11 %. Fixed: joystick mode skips the start-of-tick poll (every tick without a step was 67 / 127 cycles too long, the demo 1.4 % too long), the tick before Pac-Man steps costs 20-42 cycles more in a game, the fruit's image had no cycle count (1,796), the READY wait lacked the paddle poll of the new life.
* TASK-034-DRAW: the last drawing gaps closed on the oracle: the door's low bit (scenario K, proven by changing the code), the level icon of every level 2-26, the player switch with 3 and 5 players across the whole rotation; fixed the colour flag of the death animation (it follows $1E).

## 2026-11-08
* TASK-034-PADDLE: the original's paddle / joystick routines ($701E, $7041) ported and used for every controller (Xbox, DualShock 4, DualSense) when the first menu chose it; equal to the oracle (6,120 decisions, an 8,165-tick game and a 4,000-tick demo in joystick mode). C++ line coverage added (tools/coverage_cpp.sh; dotnet-coverage cannot measure native code, so tools/linecov does it): 94.2 % of the port's lines run, docs/CODE_COVERAGE_PORT.md.
* TASK-034-VIBRATION: vibration (Off / Low / Medium / High) for Xbox, DualShock 4 and DualSense on game events; HDR and VSync scrapped (docs/MODERNIZATION.md).

## 2026-10-29
* TASK-029g9: fruit eaten/erased, death and level-end draw sequences derived (equal to the oracle logs), level icon to level 7; scenarios A-D, F, G, H, J exact in calls and pages.
* TASK-029g8: white flash frame verified, fruit drawn, rebuilt screens after a death and after a level end exact; scenarios A (2,090 ticks), B, C (700), D (1,600), F (700) equal the oracle in calls and pages.
* TASK-029g7: ghost-eaten sequence, blue frame, respawn and energizer erase rebuilt; scenarios A, B, C, D, F: drawing calls and pages equal the oracle (B and C to the end of level 1).
* TASK-029g6: door palette rule understood; 1UP and energizer blinks rebuilt; scenario A exact in calls and 70 pages with nothing excluded; scenario D exact up to tick 465.
* TASK-029g5: score display, ghost dot redraw and door redraw; 700 ticks of scenario A: drawing calls and 70 pages equal the oracle (except the two blinks).
* TASK-029g4 (part 1): per-tick sprite calls (erase, image, blocked redraw, ghost image choice) equal the oracle log for 700 ticks; pages exact to tick 357.
* TASK-029g2/g3: score area, labels, dotted lines and icons drawn; the whole first play page equals the oracle (0 of 8,192 bytes differ).
* TASK-029g1: first play screen (walls, door, dots, Pac-Man) drawn from the state; equals the oracle page except score, text block and icons.
* TASK-029f2: start of a life rebuilt from the pack tables; the new game no longer uses oracle literals (except $78/$79); the state after every catch equals the oracle.
* TASK-029f1: ghost contact, ghost eaten, lives lost and the extra life at 10,000 points rebuilt; equal to the oracle in 9 catches, 4 eaten ghosts and 1 extra life.
* TASK-029d2d: natural tunnel recording (no pokes, 4 wraps) after fixing the controller; poked tunnel recording re-recorded with two identical replays.
* TASK-029d2c/029d4: demo stream in the C++ core (pointer equals the original on 4,000 ticks); natural tunnel recording; item test and eating rebuilt (6,294 acting ticks match).
* TASK-029d2b: tunnel (185 ticks, 8 wraps) and attract-demo recordings; Pac-Man step, tunnel transit and cell counters rebuilt; 5,657 acting ticks match.
* TASK-029d2: junction arrival, direction acceptance and tunnel flags rebuilt; equals the oracle on 5,468 acting ticks of 18 recordings.
* TASK-029d1b: step timer checked at levels 4-21 (14 new recordings); found and rebuilt a carry quirk at level >= 15; near-ghost rule from level 5 understood but not yet seen on the oracle.
* TASK-029d1: Pac-Man step timer rebuilt (reload rule, ghost-state terms, dot penalty); equals the oracle on 33,757 recorded ticks. 029d split into d1-d4.
* TASK-029c: input poll rebuilt (keys, Ctrl-S, Esc pause, demo Space, game-port switches); equals the oracle on 33,819 recorded decisions.
* TASK-029b: GameState with the golden layout (round-trips 33,832 recorded ticks) and the new-game state (equals tick 0 of all four scenarios; some values still oracle literals).
* TASK-029a: per-tick oracle recordings of the four golden scenarios (34,000 ticks) and a C++ reader; chain hashes equal the golden ones.
* TASK-029: M4 game core split into 029a-029i with a plan (docs/M4_PLAN.md).
* TASK-028l: virtual cycle clock (exact, drift-free, 100 ms catch-up cap, suspend/resume) with 9 tests.
* TASK-028k: game window class (scale, full screen, hotkeys, key codes, page copy from another thread) with 6 tests.
* TASK-028j: window, pacing and input design decided (docs/WINDOW_DESIGN.md): square pixels, virtual cycle clock, hotkeys only, GDI for now.
* TASK-028i: CMake route verified (all targets build, ctest passes, CMake-built viewer passes the window tests).
* TASK-028h: cartoons 1-3 replay exactly in C++ (vertical cartoon lines added); window shows a mid-cartoon picture (`--calls N`), pixel-exact.
* TASK-028g1: replay library; `pacman_view --script` shows a replayed original screen (0 differing pixels vs the original final page).
* TASK-028f: C++ replay of 29,422 recorded drawing calls (cartoon 1 run) reaches the original final page hash.
* TASK-028e: `pacman_view --page text` shows the 12 attract strings; window pixels equal the independent text model.
* TASK-028d: C++ dot pass (`drawDots`) equals 3 real oracle runs; the window now shows maze + dots + energizers (0 differing pixels vs an independent model).
* TASK-028c: `pacman_view --pack` shows the real maze from the local data pack; window pixels equal the independent model (0 of 483,840 differ).
* TASK-028b: Windows app window (GDI) showing a hi-res page at an integer scale; `pacman_view.exe`; window-only screenshot test compares every pixel (docs/APP_WINDOW.md).
* **Data pack (TASK-026, milestone M1):** `pacman_pack build/info`, a 60-range generated manifest (16,680 data bytes), loader that refuses any damaged or wrong-game pack (27 C++ tests).
* TASK-028a: C++ page-to-colour function with tests (class counts equal the verified Python model).
* TASK-027b3: the 3 failing vectors were a capture fault; 149 verified shifted-image pairs; all 1,891 C++ hires vectors pass.
* TASK-027 part 2 (partly): image dispatcher, big sprite and shifted image in C++; 1,741 real-call vectors byte-exact; 3 suspect shifted-image vectors open.
* TASK-027 part 1: C++ hires layer (page, lines, walls in both modes, blitters, clears, dots, tiles, text printer) with tests; walls and text match the verified models.
* TASK-031f: cartoon open questions answered (key during a cartoon is discarded, each player gets cartoons, frame tables identified).
* TASK-031e: cartoon 3 decoded and modelled exactly (814 calls); all three intermissions now have reference models.
* TASK-031d: cartoon 2 decoded and modelled exactly (482 drawing calls); golden cartoon chains now include line calls.
* TASK-031c: cartoon schedule verified, cartoon 1 modelled exactly, golden cartoon data (docs/CARTOONS.md); corrected the box-clear table (6 entries).
* TASK-034a: golden gameplay traces (4 scenarios, tick-keyed inputs, logical-state hash chain; docs/GOLDEN_TRACES.md).
* TASK-027e: hi-res colour model checked against an AppleWin screenshot (100% of 2,172 isolated pixels agree after fixing my sampling offset; the first 97.3% and its filter explanation were wrong).
* TASK-027d: wall routine and text printer modelled and verified against the oracle (including the forced $1D = 0 mode); drawing tables listed.
* TASK-027c: hi-res addressing and pixel model verified, colour model written, 22 golden screen hashes (docs/GRAPHICS.md).
* TASK-027b: all hi-res writers decoded, cartoon big-sprite routine found (docs/GRAPHICS.md).
* TASK-027a: inventory of screen writers and video switches (docs/GRAPHICS.md).
* TASK-021d: 100% of the static code map executed; the last 38 bytes under forced state.
* TASK-021c: Space in the attract delay loop and the one-digit rank prompt executed; the four carry fix-ups shown dead in practice; 38 unexecuted bytes left, none reachable.
* TASK-021b: five unexecuted runs proven dead, two more executed; corrected the sound labels (the long sound is the ghost-eaten sound).
* Unexecuted code (TASK-021): static-code coverage raised from 87.5% to 99.3%; the keyboard mode also reads a 4-switch digital joystick (`docs/UNEXECUTED_CODE.md`).
* Level tables and fruit (TASK-031 analysis): 15 level-indexed tables, fruit schedule, lifetimes, scores and sound (`docs/LEVEL_TABLES.md`, `tools/level_tables.py`, `tools/trace_fruit.py`).
* Sound analysis (TASK-032a): two tone engines, 12 note lists and a cycle-exact click-time model (`docs/SOUND.md`, `tools/sound_model.py`, `tools/trace_sound.py`).
* Ghost decision rules (TASK-030b): complete per-routine tables checked against the original code; the personalities depend on Pac-Man's direction (`docs/GHOST_RULES.md`, `tools/ghost_rules.py`).
* Pac-Man side analysis (TASK-031a): dot and energizer scoring, lives, bonus life, ghost-eating score, Pac-Man speed rule, turning (read), collision rules (`docs/PACMAN_RULES.md`, `tools/trace_pacman.py`).
* **Port skeleton (TASK-025, milestone M0):** `port/` with CMake and `build.bat`, a dependency-free test runner, SHA-256, a bounds-checked DOS 3.3 reader and the verification rule in C++ (16 tests; same answers as `tools/verify_image.py` on 7 of 8 comparison inputs, the 8th differs only in operating-system error wording). Project documents added (README, BUILDING, USER_GUIDE, CHANGELOG, KNOWN_ISSUES, LEGAL_AND_ATTRIBUTION).
* Port plan and architecture written; user decisions D1-A (local data pack) and D2-A (hand reconstruction checked against the oracle); constraint: the final result is based only on the supplied `.dsk`.
* Verifier rule confirmed by the user; release identity reconciled (Atari 1983); boot tracks found to be a modified DOS; gameplay memory compared with AppleWin.
* Earlier the same day: disassembler, 6502 core and Apple II model, coverage and rendering tools, control and table analysis (see `docs/TASK_LEDGER.md`).
* Correction: the first "read as data" statistics were inflated by the startup stub's own reads; recomputed (`docs/DATA_REGIONS.md`).

- TASK-029g10 (partly): two-player first screen, scenarios K/L/M/P; player switch after a death still open.

- TASK-029g11: two-player play and player switch equal to the oracle (scenario P, 2,299 ticks).

- Door redraw low-bit OR: proven reached (D, K) and proven to matter (mutation check).

- TASK-029g13 (part): scenario Q equal for 4,699 ticks (player 2 death + switch back); R recorded, not yet usable.

- TASK-029g13: scenario R (5,567 ticks) equal; GAME OVER sequence (21 calls) equal.

- TASK-029g14: player game-ending rule observed in both orders (scenarios R, S), all equal.

- TASK-029h0: apple2tc-master (user-provided, MIT) built locally with MSYS2 gcc; sample decompiles. Plan 029h1-029h5.

- TASK-029h1: tools/make_b33.py; image runs in a2run, game area equals the oracle at $4027.

- TASK-029h2 (part): own collector for apple2tc run data (a2tc_collect/scenarios/merge/validate), A-D recorded and validated against a2run on the game area.

- TASK-029h2b: run data of 30 scenarios, replays equal to the recordings; merged file 1,111 targets.

- TASK-029h3: apple2tc asm/C/coverage for PAC-MAN; code set equals ours except 76 never-run bytes.

- apple2tc method scrapped by the user; 029h0-h5 marked abandoned, tools removed. Back to the M4 plan (original 029h = integration).

- Full-suite checkpoint (2026-11-02): C++ 102/0 with all inputs, Python 40 files/172 tests OK. New --drawticks flag and tools/full_suite.sh.

- TASK-029g15: high score ($00-$02) survives into the next game; second-game first page equals the oracle (test added).

- TASK-029g16: player 2 level end equal to the oracle (scenario U).

- TASK-029h: GameCore/GameDriver; 53,827 ticks free-running equal the oracle (ghosts fed); pages equal end to end in 11 scenarios; first playable program pacman_play.exe (no ghosts yet). D5: 4,870 cycles per tick.

- TASK-030e planned (docs/M5_PLAN.md, rows 030e1-e9); 030e1 recorder done for A-D.

- TASK-030e3: ghost tick head (countdown, frightened timer, speed tables) equals the oracle on 33,796 ticks.

- TASK-030e4: ghost decision routines (generated C++ transliteration, 96,000 oracle vectors), junction detection and move queue equal the oracle. Decision D6.

- TASK-030e5/e6 (+ house move): special junctions, ghost move, tunnel, house release equal the oracle on 198,588 ghost records of 21 recordings.

- TASK-030e7: corner/chase countdown and reversal, energizer and eaten-ghost timer effects, life-start queues equal the oracle.

- TASK-030e9 / M5 done: ghost logic inside GameCore; 54,428 ticks free-running equal the oracle; pacman_play.exe has moving ghosts. dist/ rebuilt.

- TASK-033-S: the sound goes through a speaker model (low thump of the short dot/energizer bursts, ring-out mixed over the next sound); audio output is a WASAPI stream with a small mixer; the click lists are untouched.

- 2026-11-05: Original Colour fills the dots between same-colour dots; FPS options removed; controllers (XInput, DualShock 4, DualSense) with their words on the first menus and a Controls page; 22 achievements; first run from the disk image alone; release zip (`port\release.bat`); README, notices and docs index rewritten.
