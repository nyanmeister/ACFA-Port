# Changelog

## 0.7.6-linux.16 (2026-12-27)

- **The mission's bill, while you fly.** The game works out pay, ammunition, repairs and rank
  only when a mission ends. The port now does the same sums once a second from the live armor,
  ammunition and clock (solo and with an AI companion; not online, not in AC TEST or ORDER
  MATCH), and when the mission ends it logs its last figures beside the game's own result,
  line by line (`bill check ... match` or `differs`). Rewards that depend on counted
  objectives are marked estimated. Nothing is drawn in the game: with `ACFA_G13_FEED=<file>`
  the bill goes out as a g13pad health feed line (armor, the rank the pay would earn with the
  net pay, ammunition, repairs), with `ACFA_BILL_FILE=<file>` as plain `key=value` text.
- `--runs <dir>` puts the run folders somewhere other than `<data>/runs`, for test copies that
  share a data folder with an installed game.

## 0.7.6-linux.15 (2026-12-26)

- **GAME COLOUR and GAME HAZE on PC SETTINGS > DISPLAY.** The game's grey and brown are two of
  its own settings. Its last drawing step keeps only 40% of the picture's colour: GAME COLOUR
  puts part of it back (`+50%` is halfway to full colour). After the scene it lays light
  scattering over each map, with numbers that differ per map: GAME HAZE thins it. Both default
  to the game as shipped, apply from the next frame, and sit under the colour grade, which
  still works on top. `[display] color_restore` and `haze`, `--color-restore`, `--haze`.
- **Fixed: PC SETTINGS started AC TEST by itself.** After a trip to AC TEST, choosing PC
  SETTINGS in the SYSTEM menu with a controller could go straight into the test again: the
  button that chose it was still down when the screen opened and counted as a press on the
  selected row. A button held at opening now has to be let go first.
- For developers: `ACFA_FRAME_DUMP` writes one frame pass by pass, and four switches change
  single fragment programs for a run (README, "Looking at a frame").

## 0.7.6-linux.14 (2026-12-26)

- **TRY IN AC TEST goes straight to the test.** The row used to press its way through SYSTEM,
  the hub and ACSIS on screen. It now asks the game's own scene manager for the test, with no
  button presses, and the picture stays black until the test loads (about 3 s instead of 5).
  From the hub, SYSTEM or ACSIS; the menu walk remains as the fallback when a check fails, and
  `ACFA_AC_TEST=walk` forces it.
- **QUIT TEST brings CONTROLLERS back.** After a trip started from this row, leaving the test
  returns to the menu the trip began in and reopens PC SETTINGS on CONTROLLERS with TRY IN AC
  TEST selected, so the row, the test and the settings make a loop. RESTART and opening the
  settings inside the test keep the trip.
- **"Closing..." when the game is asked to quit.** Ctrl+Q or the window's close button shows a
  small notice at once, until the window goes (the game takes a second or two to shut down).
  It is drawn even when the game has stopped presenting pictures.

## 0.7.6-linux.13 (2026-12-26)

- **Keyboard and mouse keep the KEY GUIDE while you are using them.** With a stick beside the
  keyboard (a keypad's thumb stick and a mouse), every nudge of the stick used to switch the
  panel to that stick's pictures. Now a controller takes the guide from keyboard and mouse only
  after they have been quiet for ten seconds; a key, a click or the wheel takes it back at
  once. Between two controllers it still follows the last press at once.

## 0.7.6-linux.12 (2026-12-26)

- **The KEY GUIDE knows what a gamepad lacks.** A pad without sticks, triggers or stick clicks
  (a SNES-style pad) showed pictures of them anyway; those actions now show a dash, as any
  action with no input does.
- SNES-style pads (by name: SNES, SN30, SFC30, Super Famicom) get Nintendo letters as printed
  on them (B at the bottom, A on the right), L and R, START and SELECT. AUTO under BUTTON
  PICTURES says AUTO: NINTENDO for them.

## 0.7.6-linux.11 (2026-12-26)

- **The KEY GUIDE draws your controller's own buttons.** A PlayStation pad gets the shapes in
  their colours, an Xbox pad its coloured letters, a Switch pad its letters where that pad has
  them, each with shoulder caps, stick rings, a small d-pad and START / SELECT under the name
  the pad prints (OPTIONS, CREATE, MENU, VIEW, + and -). linux.10 showed these as words.
- **PC SETTINGS > CONTROLLERS > BUTTON PICTURES**, per controller: AUTO, PLAYSTATION, XBOX,
  NINTENDO or NUMBERS. AUTO says what it picked ("AUTO: XBOX"). A gamepad the port cannot place
  gets Xbox pictures; a joystick that needed SET UP THIS CONTROLLER gets NUMBERS (button
  numbers, hat arrows, axes) until you choose otherwise.
- For a controller you set up yourself, a picture set labels the button's place on the
  controller as your mission setup describes it: if button 6 is R2 in a mission and you made it
  CROSS in menus, "Enter" shows the right trigger's picture, because that is the button you press.

## 0.7.6-linux.10 (2026-12-26)

- **The KEY GUIDE shows what you press.** The panel that START opens in the menus, and the
  strip at the top right, used to show PS3 buttons whatever you were playing with. Now they
  show your own inputs for each action: key caps and a small mouse with the button lit for
  keyboard and mouse, the numbered buttons, hat arrows and axes of a joystick set up under
  CONTROLLERS (its menu inputs, where they differ from the mission ones), a gamepad's own
  button names. They follow the device you touched last, also while the panel is open. A dash
  means nothing does that action in menus; MENU KEYS or CONTROLLERS can give it an input.
- PC SETTINGS > GAME > KEY GUIDE: YOUR INPUTS (the default) or PS3 BUTTONS, which leaves the
  game's own panel as it was. A change shows the next time a guide is filled (reopen the
  panel, or change menus for the strip).
- Not covered: AC TEST's START MENU prompt, the KEY ASSIGN screen, the tutorial pictures.

## 0.7.6-linux.9 (2026-12-26)

- **PC SETTINGS > CONTROLLERS: TRY IN AC TEST.** Choose it and the screen closes and the game
  goes to AC TEST by itself: back from SYSTEM to the hub, ACSIS, AC TEST, about five seconds.
  It presses the game's own menu buttons and only on the menus it recognises; press any key or
  button on the way and it stops where it is. Offered when PC SETTINGS was opened from the
  SYSTEM menu, the hub or the ACSIS menu; not in a mission and not in an online room.
- Together with START + SELECT (or F2) this is the loop for trying controls: change something,
  TRY IN AC TEST, fly; START + SELECT brings the settings back over the paused test and closes
  them again. Leave with the test's own menu (START, QUIT TEST).

## 0.7.6-linux.8 (2026-12-26)

- **START + SELECT opens PC SETTINGS from anywhere you can play or choose.** Press the two
  together on a controller, or **F2** on the keyboard, in a menu or in a mission: PC SETTINGS
  opens on CONTROLLERS, and the same press closes it. In a mission the game is paused with its
  own PAUSE while the screen is up and goes on when you close it, so you can change a control,
  try it, and come back. It does nothing on the title screen, in movies and while loading, while
  the screen is waiting for you to press something for a control, and in an online room.
- To tell the pair from a single press, START and SELECT alone now reach the game 150 ms late
  (a quick tap still counts). **START + SELECT: OFF** on the CONTROLLERS page
  (`[gamepad] settings_combo = off`) removes that wait; F2 keeps working.

## 0.7.6-linux.7 (2026-12-26)

- **PC SETTINGS > CONTROLLERS, SET UP THIS CONTROLLER is now a list.** On a controller that
  already has a setup it opens showing all 20 controls and the input each one uses. Choose a
  row, press Enter (or click it) and press the button, hat or axis you want for that control;
  nothing else changes. An input another control was using moves over, and the page says which
  control lost it. Esc cancels just that change, Delete clears a row. **ASK ALL IN ORDER** is
  the guided set of questions, as before; a controller with no setup still starts with it.
- **Different inputs in menus and in a mission.** The list has a second view, **SHOWING: IN
  MENUS** (the first button below the list, or the M key). Give a control an input there and it
  uses that input whenever you are not playing a mission; every other control keeps its mission
  input unless a menu choice took it. Example: a flight stick's trigger can fire in a mission
  and be CROSS (choose) in menus. Delete returns a row to its mission input, **SAME AS IN A
  MISSION** returns all of them. A button you are holding when a menu opens or closes does
  nothing in its new meaning until you let go of it once.
- The setup is saved only by **SAVE**, both views together. The file keeps the menu choices as
  `menu.<guid>` in `[gamepad]`, beside `mapping.<guid>`.
- LIVE INPUT's small labels now also name CROSS, CIRCLE, SQUARE, TRIANGLE, START and SELECT.

## 0.7.6-linux.6 (2026-12-26)

- **Menus inside a mission no longer run away at high frame rates.** In the PAUSE dialog and
  other menus shown during a mission, one press of a direction moved the cursor several times:
  the game times its key repeat in frames (again after 16, then every 2), and a mission runs at
  your frame rate, so at 165 the repeat began after a tenth of a second. Those menus now repeat
  on the clock, as they do at 60: again after about a quarter of a second, then thirty times a
  second. Play itself is untouched.

## 0.7.6-linux.5 (2026-12-26)

- **PC SETTINGS > CONTROLLERS, LIVE INPUT:** inputs that are already given to a control are
  outlined, with the control's short name beside them where it fits; what you hold is filled;
  and during setup an input that is already taken turns red while you hold it.
- **DEAD ZONES** on the same page: one for each stick direction pair and for L2 and R2, from 0 to
  50 percent. Inside the zone the axis is at rest; outside it the value grows smoothly from zero.
  The readout shows each zone as a band around the axis's resting mark. All start at 0, which is
  how the game behaved before.

## 0.7.6-linux.4 (2026-12-26)

- **PC SETTINGS > CONTROLLERS** says what each control does. Every setup question shows the
  control's action in a mission and in menus ("In a mission: switch right weapon. In menus:
  back"), the review lists each control with what was chosen and its mission action, and LIVE
  INPUT names what you touch ("Button 3 is TRIANGLE: switch left weapon"). The words follow the
  `[gamepad]` section and the game's own KEY ASSIGN as last seen in a mission; before the first
  mission of a run they describe REGULAR-A, and the page says so.

## 0.7.6-linux.3 (2026-12-26)

Settings that used to need the settings file are now in the game, and any joystick can be used.

- **PC SETTINGS > CONTROLLERS** (Linux): every connected joystick is listed, a flight stick
  included. The page shows what the device sends, and SET UP THIS CONTROLLER asks for each
  control in turn ("press or move what should be CROSS"); a throttle lever may rest anywhere.
  The setup is saved and applies at once. FORGET THIS SETUP removes it.
- **PC SETTINGS > ONLINE**: online co-op between copies of this build, without a server. Switch
  ONLINE PLAY on (the game asks once what that means), enter your name and the addresses of the
  players you play with. It takes effect at once and can be switched off again the same way.
  Off unless you switch it on. On Linux the game still has no network of its own: the launcher's
  helper hands it the one UDP socket it asks for.
- **COLOUR GRADE** and **GRADE STRENGTH** in PC SETTINGS > DISPLAY take effect at once. Beside
  them, the last picture from a mission is shown with the original colours on the left and the
  chosen grade on the right.
- `--version` answers on any processor (two tables are now built at compile time; they used to
  be filled by AVX2 code before the program read its arguments).

## 0.7.6-linux.2 (2026-12-25)

Changes on the Linux branch, on top of 0.7.6.

- **A window closed from outside no longer crashes the game.** When another program destroyed
  the game's window, X11 reported an error, Xlib ended the process through `exit()`, and the
  game's threads crashed while it shut down. X11 errors are now logged, and a lost window ends
  the run in order.
- **Ctrl+Q quits.** In a mission played with keyboard and mouse the two keys are controls, so
  pause first there.
- **SKIP INTRO** (PC SETTINGS > GAME, on by default): the game starts at the title screen.
  `--intro` plays the save notice, the logos and the opening movie for one run.
- **Controller bindings:** the new `[gamepad]` section of `settings.ini` maps each controller
  button to a PS3 button or to one of the key-only actions, including buttons the PS3 pad lacks
  (back paddles, Guide, Share). `lstick` / `rstick` choose the sticks; `ignore` leaves a named
  controller alone.
- **BACKGROUND CONTROLLER** (PC SETTINGS > GAME, on by default): controllers drive the game
  while another window has the focus.

## 0.7.6 (2026-11-14)

Fixes from player reports, ARMORED CORE 4 imports and a mods folder.

Updating from 0.7.5: unzip the new release (into a new folder or over the old one) and start its
launcher, then click **Set up**: it rebuilds only what changed.

- **Controllers:** all connected controllers now play together as one pad. With a second device
  for the same controller (Steam Input's or DS4Windows' virtual controller beside a DualSense),
  menus moved twice per press, and when another device came first, the DualSense drove the menus
  but not the AC. A device that only ever reports the same state, such as a stuck trigger or
  stick, no longer drives the game. The game's log names the controllers in use.
- **PC SETTINGS > DISPLAY MODE:** the order is now WINDOWED, BORDERLESS FULLSCREEN, FULLSCREEN,
  and a choice applies once it rests, a moment after the last key press or when you close PC
  SETTINGS. Stepping from windowed to borderless used to pass through exclusive fullscreen and
  switch the display at every key press, which could leave the screen black for seconds on some
  monitors. The exclusive fullscreen resolution and refresh rate work the same way. The launcher
  lists the modes in the same order.
- **Title screen:** a left click on PRESS START no longer also chooses LOAD GAME on the title menu
  (GitHub issue #6).
- **IMPORT DATA** on the title menu finds ARMORED CORE 4 schematics and paint data in the
  ARMORED CORE 4 PC port's saves by itself. Saves from RPCS3 or a PS3 are copied into this game's
  savedata folder (see the README).
- **Mods folder:** files in `Saved Games\ARMORED CORE for Answer\mods` replace the game's own,
  for example a community regulation (`regulation.bin`) or other modded files in the game's folder
  layout. The game's own files stay untouched.

## 0.7.5 (2026-11-04)

A launcher fix from a player report, and faster updates from now on.

Updating from 0.7.4: unzip the new release (into a new folder or over the old one) and start its
launcher, then click **Set up**. This update builds the game in full once more (a few minutes,
longer on slower PCs); from now on, updates rebuild only what changed.

- Launcher: **Prepare files** now works when the game folder already holds the decrypted EBOOT.elf
  but not EBOOT.BIN. The game folder was checked green, but Prepare files said "Choose the game's
  folder first" and opened nothing. It now decrypts only the system modules with RPCS3 and uses
  that EBOOT.elf. When the game itself (EBOOT.BIN) is really missing, the message says so.
- Updates rebuild only what changed. Until now, every new version rebuilt the whole game during
  Set up, because the version number reached every file the build compiles.

## 0.7.4 (2026-10-29)

Fixes from player reports: the mouse camera in VOB missions, and the keys and the mouse on the
title menu, in briefings and in the hub.

Updating from 0.7.3: unzip the new release (into a new folder or over the old one) and start its
launcher, then click **Set up**: it rebuilds what changed.

- **MOUSE MODE: CAMERA** now works in missions that start with a VOB (Vanguard Overed Boost)
  flight (GitHub issue #5). The mouse did nothing for the first minute of the flight: the port
  found the player's AC only through the turning it does without the VOB. Now the camera turns from
  the first second, and the AC follows at the VOB's own turning speed (very slow at first, as with
  a controller). When the AC turns past where the camera points, it now turns back instead of taking
  the camera along (it went up to 40 degrees past it during the VOB flight).
- **MOUSE MODE: STICK** no longer keeps a slowly turning AC turning long after the mouse stops: the
  turn still to come is now limited to what the AC turns in about 2.5 seconds. A normal AC still
  turns up to half a turn per flick, but in the first part of a VOB flight, which turns less than a
  degree per second, a flick kept the AC turning for minutes.
- Keys and the mouse on screens that are not menus (GitHub issue #6). On the title menu (NEW GAME,
  LOAD GAME, ...) and in mission briefings, Enter, Space and a left click now choose, and a briefing
  skips to "Accept this mission?". Before, they pressed START and SELECT there, which those screens
  ignore. Enter, Space, Escape and Backspace also no longer open the hub's KEY GUIDE. That happened
  when they were pressed while the hub was opening, for example right after leaving a briefing. Tab
  still opens the KEY GUIDE.

## 0.7.3 (2026-10-24)

Crash and movie fixes from player reports, keyboard and mouse closer to the controller, the mouse
in more menus, an optional fix for some ORDER MATCH opponents.

Updating from 0.7.2: unzip the new release and start its launcher, then click **Set up**. This
time it rebuilds more of the game than usual (the recompiler changed), which takes a few
minutes.

- Fixed: the ORDER MATCH against Dario Empio (Collared 11) crashed once his Primal Armor was
  hit below 40 % ("host exception 0xc0000005 ... f_00d34a38"), and the one against Lilium
  Wolcott (Collared 2) could do the same when her energy ran low. Their AI scripts call a
  misspelled function there; the game recovers from such script errors on the console, and now
  does in the port too (the match goes on as on the PS3).
- Movies (the intro, briefings, chapter movies) on PCs with few processor cores: on two logical
  processors the intro ran at about a quarter of its speed with broken sound; it now plays at
  full speed. The movie player's helper processors waited for work by spinning, which took the
  processor time away from the threads that give them that work.
- New: **ORDER MATCH AI FIXES**, on by default (PC SETTINGS, new page GAME). Some ORDER MATCH
  opponents' AI scripts have slips that make them fight below what was written: Dario Empio
  (Collared 11) and Lilium Wolcott (Collared 2) call misspelled functions, Fragile (Collared 17)
  fires his back weapons with the arm weapons' odds, Kamisori Johnny's (Collared 21) extra attack
  stops with a script error, Collared 6 and ORCA 02 name weapons that do not exist. These are
  corrected when a match loads its opponent: the opponents do what their scripts say, and some
  fight harder than on the console. Turn it OFF for the matches as on the PS3.
- The mouse turns and looks as a precise right stick (new default, **MOUSE MODE: STICK** in PC
  SETTINGS): the AC turns exactly as far as the mouse moves, as fast as it can turn, with the
  game's own smoothing; a quick flick turns the whole way at the AC's top turning speed (up to half
  a turn), and quick turns work with a fast sideways flick and the quick boost key.
- The earlier free mouse camera stays as **MOUSE MODE: CAMERA**, and now only the camera turns
  freely: the FCS locks on and fires along the AC's front and the AC moves along its own facing, as
  in the game, so it no longer locks on to or shoots at targets behind it. Turning keys no longer
  cut quick turns short.
- Keys pressed and released within one frame are no longer lost.
- New keys for missions (PC SETTINGS, KEYBOARD): **QUICK TURN LEFT / RIGHT** (Z / X), the
  controller's quick turn (the right stick sideways with the quick boost); hold the key to keep
  turning. Without a key until you choose one: **2-STAGE QUICK TURN LEFT / RIGHT** (about 120
  degrees), **2-STAGE QUICK BOOST** (the quick boost half pressed for its charge, then fully:
  about twice as far), **QUICK BOOST HALF PRESS** (hold it, then press the quick boost key for
  the second stage) and **ASSAULT ARMOR** (both weapon switches and overed boost together; it
  needs an overed boost part that has it). A settings file from an earlier version gets Z and X
  where no other control uses them.
- Keys keep their actions under every control type: with KEY TYPE REGULAR-B or an own KEY
  ASSIGN (ACSIS > OPTION) the keys still fire the weapon, boost and so on that they do with
  SIMPLE / REGULAR-A; PC SETTINGS shows the button each key presses in missions.
- PC SETTINGS: long captions (MOUSE SENSITIVITY X / Y) and the render scale's resolution are no
  longer cut off.
- Launcher: a **Game update** row under Game folder, to choose the game's update package (01.35)
  or the regulation.bin from it directly. Still optional: without it the disc's balance data is
  used. An update chosen after the files were prepared installs with **Install update**.
- The mouse in more of the game's menus: ACSIS > ASSEMBLE, STABILIZER and SHOP (click a slot in
  the top row to pick it, a part to equip it; the wheel scrolls through the parts), TUNE (the
  cursor was missing there and a click pressed START; now categories and items by click, the
  value with the arrow keys), DESIGN's schematics, and the ◀ ▶ arrows of choice rows (OPTIONS >
  COCKPIT, ...) and of TUNE's categories. Lists move the way the D-pad moves them. Still by keys:
  the colour editor's sliders and palette, the emblem picker, DESIGN's tabs.

## 0.7.2 (2026-10-18)

Faster: much higher frame rates, smoother mission starts, less CPU time for movies.

Updating from 0.7.1: unzip the new release (into a new folder or over the old one) and start its
launcher, then click **Set up**: it rebuilds what changed.

- Higher frame rates: with the frame rate uncapped, the heaviest mission runs at about 190
  instead of 84 frames per second on the test PC (Ryzen 9 5900X, RTX 4090), the first mission at
  about 250. The game's main thread needs about a fifth of the CPU time per frame it did, which
  helps slower PCs at 60 fps too.
- Smoother mission starts: the first frame of a mission no longer stops for about a fifth of a
  second, and the frames of the sortie loading screen are shorter.
- Compressed textures stay compressed on the graphics card (less video memory), and movie frames
  need about a quarter of the CPU time they did to reach it.

## 0.7.1 (2026-10-17)

A fix for the sky on some graphics cards, and license notices and published sources in order.

Updating from 0.7.0: unzip the new release (into a new folder or over the old one) and start its
launcher, then click **Set up**: it rebuilds what changed.

- Fixed: on some graphics cards (reported on an AMD Radeon RX 6600), parts of the sky showed as
  large darker triangles that flickered from frame to frame.
- The zip's README.txt ends with the license notices of the mingw-w64 runtime that the launcher
  contains (also in `licenses/` in the repository).
- `LICENSE` is the plain MIT license; the credit and the note on what it covers are in
  `THIRD_PARTY.md`.
- The repository holds exactly the sources the launcher carries.

## 0.7.0 (2026-10-16)

PlayStation controllers without extra programs, and a launcher that says only what helps.

Updating from 0.6.0: unzip the new release (into a new folder or over the old one) and start its
launcher; in a new folder it finds your install (**Use it**). Then click **Set up**: it rebuilds
what changed.

Controllers
- PlayStation controllers work directly: DUALSHOCK 4, DualSense and DualSense Edge, over USB or
  Bluetooth, also when connected while the game runs (before, only Xbox and other XInput
  controllers were read, so a PlayStation controller needed DS4Windows or Steam). Buttons as on
  the PS3 controller; Share / Create or the touchpad click is SELECT. No vibration on them yet.

Launcher
- The window says only what helps: the next step, or what is wrong. No more "Ready." or
  "Ready to play." (PLAY becomes clickable when the game is ready), no repeated size and folder
  under the Game data row, no notes after the shortcuts change.

## 0.6.0 (2026-10-16)

One flow from the download to playing, updating and removing the game.

Updating from 0.5.0: unzip the new release into a new folder or over the old one and start its
launcher. In a new folder it finds your 0.5.0 install (beside it, in Downloads or under Local
AppData) and offers to use it; then click **Set up** (it rebuilds what changed; tools, files,
settings and saves stay).

Launcher
- A first start is guided step by step: the game folder, the decrypted files (Prepare files, or
  your own), the game data (a new row: where it goes, the space it needs, **Change...**) and Set up.
- Before anything goes into your Downloads folder (Windows' cleanup can delete old files there) or
  a folder OneDrive syncs (gigabytes to upload; files can become online-only), the launcher proposes
  your Local AppData folder or one you choose, showing the space needed.
- A new release unzipped into a new folder finds your earlier install and offers to use it, or to
  move its game data beside the new launcher (same drive): no Prepare files and no download of the
  build tools again.
- An update rebuilds only what changed (before, Set up rebuilt the whole game after each update).
- After the first Set up, the launcher offers a desktop shortcut and a Start menu entry
  (**More...** adds or removes them later); a newer launcher started from another folder makes
  them open itself.
- **More... > Remove game data...** deletes what the launcher and the game put on the disk, listed
  with sizes; your saves and settings only when you tick that box, and they are then kept as a
  backup. **More... > Install folder** became the Game data row's **Change...**.

Release
- The README explains Windows SmartScreen's warning (the launcher is not code-signed) and how to
  check the download against the SHA-256 on the release page.

## 0.5.0 (2026-10-16)

The mouse moves the camera, new default keys, and the port's icon.

Updating from 0.4.0: unzip over the old release (replace `ACFA-Launcher.exe`), start the launcher
and click **Set up** (it rebuilds what changed; tools, files, settings and saves stay).

Mouse and keyboard
- Mouse camera: the mouse moves the camera at once, at any speed, by exactly the angle the mouse
  moved (0.09 degrees per count at sensitivity 1.0; no smoothing, acceleration or dead zone), and
  the AC turns to where the camera points with its own turning and stops there. The game still
  places the camera (distance, height, the ground) and still smooths the AC's own movement; the
  camera's half-second swing after a turn of the view is gone while the mouse has the camera.
  Once the AC points where the camera does and the mouse rests, the camera rides with the AC
  again. A controller used after the mouse gives the camera back to the game.
- New default keys for missions: the mouse moves the camera, W A S D move, left click Square
  (left arm weapon), right click Cross (right arm weapon), middle click L3, Q L1 (overed boost),
  E R1 (shoulder weapon), Space L2 (boost), Shift R2 (quick boost), C Circle, Ctrl Triangle, V R3
  (reset view), the arrow keys the D-pad, Tab START (Escape too), Enter SELECT. A settings file
  that still has 0.4.0's default keys gets the new ones; keys you changed are kept.
- After the system's save or load list, its questions or its text entry, the game gets the
  controller's full state again as soon as the dialog closes (from the Armored Core 4 port, whose
  menus moved by themselves without it).

Release
- The launcher and the game have the port's icon.

## 0.4.0 (2026-10-16)

Fixes from play-testing 0.3.0, and a smaller download.

Release
- The release zip holds two files: `ACFA-Launcher.exe` and `README.txt`. The launcher carries the
  port's sources and unpacks them into its install folder (`local\source`) when it needs them;
  the launcher's file properties and title bar show its version. Updating: unzip over the old
  release, start the launcher, click **Set up** (it rebuilds what changed; tools, files,
  settings and saves stay). 0.3.0's source files beside the launcher are no longer used
  (README: Setup).

Game files
- **Prepare files**: you answer RPCS3's own questions. When RPCS3 asks "Install firmware:
  ...PS3UPDAT.PUP?" (click **Yes**) or, for the game's update, "Do you want to install this
  package?" (click **Install**), the launcher brings the question to the front, says what it asks
  and what to click, and waits for you. **No**, or closing the question, stops Prepare files with
  nothing left half-done; **Cancel** on the update's question goes on without the update (the
  disc's balance data is used). Other RPCS3 windows are handled the same way. Decrypting the files
  yourself and choosing their folder works as before.

Mouse and keyboard
- Mouse look: the AC turns and the view pitches by exactly the angle the mouse moved (0.09
  degrees per count at sensitivity 1.0), with no smoothing, acceleration or dead zone. A movement
  faster than the AC can turn is not cut short: the AC turns at its full turning speed until it
  points where the mouse points. The same at every frame rate.
- Tutorial: every step can be done with keyboard and mouse; turning and looking up and down with
  the mouse count like the stick held for as long.
- Menu cursor: in every menu it comes back as soon as the mouse moves (after PC SETTINGS, a
  mission's end, the pause menu, the tutorial and movies); keys or a controller hide it.
  Cutscenes, movies, the intro and other scenes without a menu show no cursor, even when the
  mouse moves. Outside missions the game no longer holds the mouse.
- Fixed: clicks on the game's small message boxes ("Enter pilot name.", the tutorial's restart
  notice, the client choice's notes and confirmation) did nothing.
- Fixed: the cursor blinked when it moved onto another client in CLIENT SELECT, and a click made
  just as it got there was lost.
- A click continues the mission report (it waits for the confirm button, which a click did not
  press).

Display
- Saving, loading, questions and text entry (the pilot name) appear inside the game's picture
  (they were Windows dialogs): the window keeps its mode, size and position during and after
  them, in borderless and windowed (exclusive fullscreen still to be checked). Point and click,
  or use the keyboard (type, Enter, Escape, arrows).
- Fixed: when the display went away in exclusive fullscreen while the game was in front (a
  monitor switched off or dropping out), the game switched the display mode again and again; it
  now enters exclusive fullscreen again when you come back to it (Alt+Tab) or choose the mode.
- Fixed: with no monitor attached, or a display that does not wait for its refresh, the game ran
  far too fast; its own clock paces it then.

## 0.3.0 (2026-10-15)

Game files
- `EBOOT.BIN` and 10 system modules of PS3 system software 4.93 are decrypted by your RPCS3. **Prepare files** in the launcher does it in one step with your `rpcs3.exe` and
  the update file `PS3UPDAT.PUP` (a private copy of RPCS3; your RPCS3 is not changed), or you
  choose a folder with files you decrypted yourself. Each file is checked by its SHA-256; the
  port decrypts nothing and downloads no system software.

Display
- The game renders at your window's or screen's resolution (text and interface sharp at 1440p
  and 4K), with a render scale from 50 % to 200 %; sun glare stays as on the PS3 at any
  resolution.
- Borderless fullscreen at your display's own resolution is the default; monitor choice;
  windowed, borderless and exclusive fullscreen as before.
- Frame rates: 30, 60, 120, 144, your display's refresh rate and uncapped, each checked in a
  mission (same movement and turning as at 60).

Mouse and keyboard
- Menus with the mouse: a cursor in the game's style, items highlighted under it, click to
  choose, right click to go back, wheel to move, sliders follow a click or drag, list rows.
- Menus with the keyboard: arrows or W A S D, Enter or Space, Escape or Backspace, Tab (START),
  Q / E (pages); Enter, Escape or a click on the title screen and in movies.
- Separate X and Y mouse sensitivity and inversion; a MENU KEYS page in PC SETTINGS to change the
  keys for menus.
- Mouse look also in the tutorial; the game takes the mouse as soon as a mission, the tutorial,
  AC TEST or an order match starts (also after menus used with the keyboard) and again when you
  come back with Alt+Tab.

Launcher, settings, saves
- A simpler launcher: the game folder, the decrypted files (**Prepare files**), **Set up**,
  display mode, resolution, frame rate and **PLAY**; the rest under **More...**.
- The game opens only its window (no console window).
- Settings and saves in `Saved Games\ARMORED CORE for Answer` (copied once from the install
  folder); presets for modest PCs and handhelds; **Reset all settings...**; **Play in safe mode**.
- When the game stops with an error, the launcher shows it; logs contain no personal data.

## 0.2.0 (2026-10-13)

- PS3 system software 4.93 as an alternative to the disc's 2.41 (replaced by 0.3.0's decrypted
  files).
- Fixed: a recompiler error that let some instructions overwrite a condition the game then
  tested (eleven places in the game's code).
- Fixed: a cause of a rare crash between the title and the hub (the graphics command buffer could
  be overrun by one command).

## 0.1.0 (2026-10-13)

- First release: the launcher (game file checks, setup with progress, settings, saves, Play),
  PC SETTINGS in the game's SYSTEM menu, keyboard and mouse bindings, frame rates above 60 in
  missions.
