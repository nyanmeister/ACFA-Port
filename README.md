# ARMORED CORE for Answer: unofficial PC port

A native Windows version of ARMORED CORE for Answer (PS3, USA, BLUS30187). The game's own PS3 code is translated into a real Windows program, built on your PC from your own copy of the game. This project contains no game data, no game code and no keys, and it decrypts nothing.

<img width="2560" height="1440" alt="acfa_9pvp7D5lZs" src="https://github.com/user-attachments/assets/c287c4dc-409d-46a1-a9f4-388cf41ccd64" />

Not affiliated with, endorsed or sponsored by FromSoftware, Ubisoft, Sony Interactive Entertainment or any other rights holder. ARMORED CORE is a trademark of its owners.

## Highlights

- Native, not emulated. The whole game runs as a 64-bit Windows program.
- Resolution options. The game draws at your screen's own resolution, in borderless, windowed or fullscreen.
- Render scale from 50% to 200%.
- High frame rates. 30, 60, 120, 144, your monitor's refresh rate or uncapped and the same game speed at every frame rate. Menus and movies stay at 60.
- Full mouse support. By default the mouse works like a precise right stick, with raw input: your AC turns exactly as far as you move it. A camera mode is in PC SETTINGS. The mouse also works in the game's menus, including the ACSIS garage.
- PC SETTINGS inside the game. An entry in the game's own SYSTEM menu, where HDD INSTALL was on the PS3: display, frame rate, mouse, keys and game options, all in game.

<img width="2560" height="1440" alt="acfa_J345U43DN5" src="https://github.com/user-attachments/assets/9dbfee69-26c8-446a-929c-e58336b61894" />


## How it works

Static recompilation. A recompiler reads the game's ~4.5 million PowerPC instructions and turns them into C++: about 71.000 functions, with every indirect jump resolved. Your PC's compiler then builds a native 64-bit Windows program.

SPU programs are translated ahead of time too, with an interpreter as a safety net. The RSX command stream becomes Direct3D 11, and the game's shaders become HLSL, drawn at your resolution. Graphics, audio, input, files and saves are reimplemented in C++. a few complex firmware parts run as recompiled code from your own system files, so they behave exactly as on the console: the SPU task system and the movie and audio decoders.

It shares this runtime with the Armored Core 4 port. The two games share an engine family and middleware.

Nothing from the game is in this repository. Everything game-derived is generated on your PC from your own copy. Setup downloads a compiler toolchain (about 250 MB) once and takes a few minutes.

## Install

### What you need

- Your own copy of ARMORED CORE for Answer (US disc, BLUS30187). You need the disc's files, meaning the folder that contains 'PS3_GAME'.
- RPCS3, used once during setup to decrypt a few of your game files.
- The PS3 system software 4.93 file 'PS3UPDAT.PUP' from [Sony's PS3 system software page](https://www.playstation.com/en-us/support/hardware/ps3/system-software/).
- Optional: the game's update 01.35, the file 'UP0001-BLUS30187_00-AC45000004141906-A0135-V0100-PE.pkg'. Without it, the game uses the disc's own balance data.
- About 4 GB of free disk space and an internet connection.

### Steps

1. Download `ACFA-Port-<version>.zip` from [Releases](https://github.com/SulphurS16/ACFA-Port/releases/latest).
2. Right click the zip, choose **Extract All...**, and pick a folder with enough space, for example 'C:\Games\ACFA-Port'.
3. Open that folder and start 'ACFA-Launcher.exe'.
4. Under **Game folder**, choose the folder that contains 'PS3_GAME'.
5. Optional: under **Game update**, choose the update file. If it is inside the game folder, the launcher fills it in by itself.
6. Click **Prepare files** and choose your 'rpcs3.exe' and 'PS3UPDAT.PUP'. The launcher uses your RPCS3 to decrypt the files the port needs. When RPCS3 asks "Install firmware?", click **Yes**; if you chose the update, click **Install** when it asks about the package. This takes about a minute and doesn't change your RPCS3.
7. Click **Set up**. It downloads the build tools and builds the game. This takes a few minutes and is only needed once.
8. Choose whether you want a desktop shortcut and a Start menu entry.
9. Click **PLAY**.

From now on, you can start the game from the shortcut.

> [!NOTE]
> Already decrypted the files yourself? Skip step 6 and choose their folder under **Decrypted files** instead. **More... > Which files does the port need?** lists them.
>
> Got the update later? Choose it under **Game update**, click **Install update** (your RPCS3 installs it), then **Set up**.

## Update

Unzip the new release into a new folder or over the old one, start its launcher and click **Set up**. It finds your earlier install and rebuilds only what changed; your settings and saves stay. If your game data is in the old release's folder, keep that folder, or choose **Move it beside this launcher**.

## Uninstall

**More... > Remove game data...**, then delete the launcher's folder. Saves and settings stay unless you tick their box; they then go to a backup folder.

## Controls

Controllers work like the PS3 pad and can be connected at any time:
- **PlayStation** (DUALSHOCK 4, DualSense, DualSense Edge; USB or Bluetooth): Options = START; Share / Create or the touchpad click = SELECT. No extra program needed. No vibration yet.
- **Xbox and other XInput controllers:** A = Cross, B = Circle, X = Square, Y = Triangle, LB / RB = L1 / R1, LT / RT = L2 / R2, Menu = START, View = SELECT, stick clicks = L3 / R3.

All connected controllers play together as one pad. What a button does in a mission is set in the game's own options (ACSIS > OPTION > CONTROL OPTIONS).

Press **START + SELECT** together or **F2** in a menu or mission (not while you are in an online room) to open **PC SETTINGS > CONTROLLERS**. Press either shortcut again to close. Missions pause while you adjust settings and resume when you close.

From the hub, SYSTEM or the ACSIS selector, choose **TRY IN AC TEST** at the top of **CONTROLLERS** to go straight to the test.
In AC TEST, press **START + SELECT** or **F2** to adjust settings and keep flying. Choose **QUIT TEST** to return to **CONTROLLERS**, with **TRY IN AC TEST** selected.
If the shortcut can't start the test directly, it follows the menus for you. Press any key or controller button to cancel while the menus advance. After a menu walk, **CONTROLLERS** reopens over ACSIS.

Set **START + SELECT** to **OFF** (`[gamepad] settings_combo = off`) to remove the 150 ms wait for individual presses. F2 still works.

**SYSTEM > PC SETTINGS > CONTROLLERS** lists connected controllers. Windows lists XInput and supported PlayStation controllers. Choose **DEAD ZONES** on either platform to ignore drift. Adjust each stick's X (left/right) and Y (up/down), L2 and R2 from 0% to 50% in 1% steps. The default is 0% for all six. The remaining travel scales smoothly to full. Each controller uses these settings before its inputs are combined with the others.

Use Left and Right, the D-pad or the mouse. Move the stick to test it. On Linux the white marker shows the raw position, even inside the shaded dead zone. Use **BACK** or Esc to return. The values are saved in `[gamepad]` as `deadzone.leftx`, `deadzone.lefty`, `deadzone.rightx`, `deadzone.righty`, `deadzone.l2` and `deadzone.r2` (for example `deadzone.leftx = 12`).

Choose a **DEVICE**, then use Left and Right on **BUTTON PICTURES** to change the key guide for that controller. **AUTO** shows which set it picked, for example **AUTO: XBOX**. The change takes effect right away and leaves the controls alone. **FORGET THIS SETUP** keeps your picture choice.

In `settings.ini`, under `[gamepad]`, set `glyphs.<guid>` to `auto`, `playstation`, `xbox`, `nintendo` or `numbers`. On Linux, controllers with the same GUID share the choice. On Windows, XInput remembers it by player slot (for example `glyphs.xinput-1 = xbox`) and PlayStation controllers by USB vendor and product ID (for example `glyphs.hid-054c-0ce6 = playstation`).

On Linux you can also set up a joystick or change a controller's layout. **LIVE INPUT** outlines assigned inputs and fills held ones. During setup the outlines follow your answers. Red means you are holding an input already assigned to another control.

1. Choose **DEVICE** with Left and Right. **LIVE INPUT** shows the last button, hat direction or axis you moved that is still active. It shows what that input does with the current setup, or “not set up” for an unmapped input. Page Up and Page Down show more inputs on large devices.
2. Centre the sticks and put any throttle at its idle end. Choose **SET UP THIS CONTROLLER**. If the controller has a layout, the list shows its current controls. Otherwise the questions start in order.
3. Press **M** or select the **SHOWING** button below the list to switch between **IN A MISSION** and **IN MENUS**. Click a row or select it with the arrow keys and press Enter to change one control. Esc cancels just that change.
4. **IN A MISSION** sets the main layout. Using an input assigned to another control moves it here. Delete or Backspace clears the selected control. **ASK ALL IN ORDER** starts a fresh set of questions. Space skips a control, leaving it unassigned, and Backspace goes back one. Each input can be used only once. After the last question you return to the list.
5. At each prompt, press a button, push a hat or move an axis, then return everything to its starting position. For sticks, show left and up. The opposite directions follow automatically. For L2 and R2, use a button or move an axis from an end for full travel, or from the centre for half travel. You can use opposite halves for separate controls.
6. **IN MENUS** shows menu choices in bright text. Dim rows follow the mission layout unless another menu choice takes their input. For example, choose your flight stick's fire trigger for CROSS to confirm in menus. The firing control then has no input in menus. Delete or Backspace removes one menu choice. **SAME AS IN A MISSION** removes them all. A held input that would press a new button or trigger when you enter or leave a menu must be released first.
7. **SAVE** and **CANCEL** apply to both views. Esc on the list or during the full set of questions leaves without saving.

The descriptions follow `[gamepad]` and the game's **KEY ASSIGN** from your last mission. Before your first mission in a session they use **REGULAR-A**. After changing the game's control type or key assignment, start a mission to update the descriptions.

**SAVE** applies immediately to controllers with the same device ID (GUID). Under `[gamepad]`, `mapping.<guid> = <SDL mapping>` stores a custom mission layout. The optional `menu.<guid>` stores only the menu choices, for example `menu.<guid> = a:b1,dpup:h0.4,`. It also works with SDL's original layout. **FORGET THIS SETUP** asks before removing both and restoring SDL's original layout. A joystick without an original layout returns to **NOT SET UP YET**.

On Linux the `[gamepad]` section of `settings.ini` says which button of your controller is which PS3 button, so buttons can be swapped or moved. It also takes buttons the PS3 pad lacks (back paddles, Guide, Share) and puts the key-only actions on a button: quick turns, 2-stage quick turn and quick boost, quick boost half press, assault armor. `lstick` and `rstick` choose the stick that moves and the stick that looks; `ignore` names controllers the game should leave alone. Controllers keep working while another window has the focus (PC SETTINGS > GAME > BACKGROUND CONTROLLER, on by default).

# Mouse and keyboard support

Keyboard and mouse in missions (defaults). The keys keep these actions under every control type (KEY TYPE):

| Action | Keys |
| --- | --- |
| Move | W A S D |
| Turn and look | Mouse |
| Left / right arm weapon | Left / right click |
| Shoulder weapon | E |
| Switch right / left weapon | C / Ctrl |
| Boost (hold to rise) / quick boost / overed boost | Space / Shift / Q |
| Quick turn left / right | Z / X |
| Reset view | V |
| Lock (L3) | Middle click |
| Pause | Tab or Escape |
| SELECT / D-pad | Enter / arrow keys |
| Release the mouse | F1 |
| Fullscreen | F11 or Alt+Enter |
| Quit (Linux) | Ctrl+Q; in a mission played with keyboard and mouse, pause first |

The mouse works like a precise right stick (**MOUSE MODE: STICK**, the default): your AC turns exactly as far as you move it, as fast as it can turn. A fast sideways flick with quick boost does a quick turn. **MOUSE MODE: CAMERA** moves only the camera, freely; the AC turns after it at its own speed, and aims and moves as in the game. Both modes use raw input, with no mouse acceleration.

Not on a key until you choose one in PC SETTINGS: 2-stage quick turn left / right, 2-stage quick boost, quick boost half press and assault armor (needs an overed boost part that has it).

In menus:
- **Mouse:** point and click; right-click goes back; the wheel scrolls; drag sliders. This includes ACSIS (ASSEMBLE, STABILIZER, SHOP, TUNE, DESIGN). The colour editor, the emblem picker, DESIGN's tabs and TUNE's values still use keys.
- **Keys:** arrows or W A S D move, Enter or Space choose, Escape or Backspace go back. This works on the title screen and in mission briefings too.
- **PS3 buttons:** Tab = START, Q / E = L1 / R1.

All keys can be changed in game under **SYSTEM > PC SETTINGS**, which also shows the PS3 button each key presses.

## Key guide

Press **START** (Tab by default) to see the controls for the current menu. The **KEY GUIDE** and the strip at the top right follow the last device you used, even with the guide open. Keyboard and mouse keep it for ten seconds after their last key, click or mouse movement, so a stick used beside them (a keypad's thumb stick with a mouse) does not flip the pictures at every nudge. They show keys, mouse buttons or controller pictures. A dash means nothing is bound.

**CONTROLLERS > BUTTON PICTURES** defaults to **AUTO**. PlayStation pads get PlayStation shapes, Xbox pads get Xbox letters, and Switch Pro controllers and Joy-Cons get Nintendo letters. SNES-style pads get Nintendo letters with START and SELECT. Other gamepads use Xbox pictures. A control the pad does not have (a SNES pad has no sticks, triggers or stick clicks) shows a dash. A joystick that needs a setup to work gets **NUMBERS**, which shows button numbers, hat directions and axes. On a gamepad without a saved setup, **NUMBERS** shows button names.

Pictures follow the positions you set **IN A MISSION**, even when you use a button for something else **IN MENUS**. For example, if button 1 is CROSS and button 6 is R2 in missions, and you choose button 6 for CROSS in menus, **Enter** shows **RT** with Xbox pictures. An input with no mission position keeps its number, hat direction or axis.

Under **SYSTEM > PC SETTINGS > GAME > KEY GUIDE**, choose **YOUR INPUTS** (the default) or **PS3 BUTTONS** (`key_guide = false` under `[game]` in `settings.ini`). Each guide changes the next time the game fills it. Reopen the panel or change menus to refresh the strip.

This leaves AC TEST’s **START MENU** prompt, **KEY ASSIGN**, tutorial pictures and button pictures inside other game text alone.

## Settings and saves

- Display mode, resolution, render scale (50–200 %) and frame rate (30, 60, 120, 144, your display's rate or uncapped) are set in the launcher or in game under **SYSTEM > PC SETTINGS**. Game speed is the same at every frame rate.
- The launcher has presets for modest PCs and handhelds under **More...**.
- In **SYSTEM > PC SETTINGS > DISPLAY**, adjust **COLOUR GRADE** and **GRADE STRENGTH** with the original colours on the left and your choice on the right. The preview shows a picture from your last mission or AC TEST, even after you restart the game. If there’s no picture yet, it shows the screen you came from. The cyan interface keeps its colours. Under `[display]` in `settings.ini`, set `grade` to `off`, `horizon`, `ember` or `clarity` and `grade_strength` to 0–100. Use `--grade` and `--grade-strength` for one run.
- On the same page, **GAME COLOUR** puts back some of the colour the game takes out in its last step. Lower **GAME HAZE** to thin the haze over the map. How much difference you see varies by map. Both take effect on the next frame in a mission. The saved preview can’t show the change. Under `[display]` in `settings.ini`, both settings take values from 0 to 100. The defaults (`color_restore = 0` and `haze = 100`) keep the game as shipped. Try `--color-restore 50 --haze 50` for one run to put back half the missing colour and keep half the haze.
- **SKIP INTRO** (PC SETTINGS > GAME, on by default; `--intro` plays it for one run) starts the game at the title screen, without the save notice, the logos and the opening movie. The opening movie still plays if you wait a minute at the title screen.
- **ORDER MATCH AI FIXES** (PC SETTINGS > GAME, on by default) corrects slips in some ORDER MATCH opponents' AI scripts. They then fight as their scripts were written, and some are harder than on the PS3. Turn it OFF to play them as on the PS3.
- In **SYSTEM > PC SETTINGS > ONLINE**, turning **ONLINE PLAY** on opens the UDP port immediately. The game asks once. **ONLINE NOW** shows ON with any local addresses supplied by the network helper, OFF, or the reason the port could not open. Turning play off closes the port. Changing **PLAYER NAME**, **PORT**, **PLAYERS** or **LOCAL SEARCH** while online restarts the connection and leaves your room.
- If you started offline and co-op still asks for an update, return to the title screen with **ONLINE PLAY** on and press START again. The game checks for updates there.
- Choose a different **PLAYER NAME** from your friends (up to 16 letters, digits, `-` or `_`). Each player hosts their own rooms. With **LOCAL SEARCH** on, you can find each other on the same local network. Otherwise, each player should open **PLAYERS** and add the others' addresses. Select a listed address to remove it. Everyone must be able to reach everyone else on their **PORT** (UDP, default 3658). If a friend's port differs from yours, include it with their address, for example `192.168.1.2:3659`.
- Settings and saves are in `Saved Games\ARMORED CORE for Answer`. **More...** in the launcher backs up and restores saves. Saves don't work on a PS3.
- PS3 saves work once you have decrypted them. Copy each save folder (named 'BLUS30187...') into the savedata folder above.
- RPCS3 saves should work as they are. Copy the same 'BLUS30187...' folders from RPCS3's savedata folder.

Only saves from the US version (BLUS30187) are found.

## AC schematics and paint from ARMORED CORE 4

The title menu's **IMPORT DATA** brings over your AC schematics and paint data from ARMORED CORE 4 (US version), as on the PS3.
- **From the ARMORED CORE 4 PC port:** nothing to copy. The import finds your AC4 saves in `Saved Games\ARMORED CORE 4` by itself.
- **From RPCS3 or a PS3:** copy the folders `BLUS30027ASSMBLY064` (schematics) and `BLUS30027PAINT014` (paint) into `Saved Games\ARMORED CORE for Answer\savedata`. PS3 saves must be decrypted first; RPCS3 saves work as they are.

## Mods and community regulations

Files in `Saved Games\ARMORED CORE for Answer\mods` replace the game's files of the same name, while the game's own files stay untouched:
- **A community regulation** (for example 1.99): put its `regulation.bin` into `mods`, then choose the regulation in game under **ACSIS > OPTION > REGULATION**.
- **Other mods:** use the same folder layout as the game's `PS3_GAME\USRDIR`, for example `mods\bind\ingamescript.bnd`.

The folder is read when the game starts. Remove the files to play with the game's own data again.

## Troubleshooting

If **TRY IN AC TEST** gets stuck, set `ACFA_AC_TEST=walk` before starting the game to use the menu walk every time.

## Developer notes

Set `ACFA_BILL_FILE=/tmp/acfa-bill` to publish a mission bill every second. `est=1` uses nominal objective rewards, `next` is the extra balance needed before the companion split for the next rank (zero at S), and `valid=0` means unavailable or finished.

### Looking at a frame

Set `ACFA_FRAME_DUMP=/tmp/acfa-frames` in the game's environment before launch. Press **F9** or run `touch /tmp/acfa-frames/dump`. The renderer consumes the file at a flip and records through the next flip. Readback and PNG compression can stall the game. Each request gets a new `frame-001/`, `frame-002/`, etc.

- Start with `passes.txt` and `pass-01.png`, `pass-02.png`, etc. A pass groups draws and clears to the same colour targets. Images preserve alpha and use the render resolution. Float channels clamp to [0, 1]. Extra MRTs get suffixes like `-B`. Depth-only passes have no colour image. `final.png` is the game picture before PC grading, letterboxing and overlays.
- `draws.tsv` lists submitted game draws. Follow `rt:3` to pass 3 or `rt:earlier` to a retained surface. Sizes are guest pixels, rectangles are x,y,width,height, and counts are submitted vertices or indices. Blend factors and equations pack RGB in the low 16 bits and alpha in the high 16. `fullscreen` checks a triangle or two-triangle quad against the viewport and scissor before depth and alpha tests.
- For full-screen draws, `fp-<id>.hlsl` is the compiled shader's source. `fp-<id>.txt` lists the effective values per draw, with decimal `const` equal to the index in `fc[]`. Use the hexadecimal `fp` column for experiments.

Set these before launch, independently of dumping. Try one change at a time and restart to change it. Replace the example IDs with ones from your frame.

| Environment setting | Effect |
| --- | --- |
| `ACFA_FP_SKIP=0123456789abcdef,0123456789abcde0` | Omit draws using these programs. SKIP wins over COPY. |
| `ACFA_FP_COPY=0123456789abcdef` | Sample unit 0 at the draw's first texture coordinate and output that colour. Accepts comma-separated IDs. |
| `ACFA_FP_CONST='0123456789abcdef:0:1,0,0,1;0123456789abcdef:2:0,0,0,0'` | Replace one or more four-float constants on every matching draw, after GAME COLOUR and GAME HAZE. |
| `ACFA_FOG_SCALE=0.5` | Halve the fog blend from the RSX fog factor. Use 0 to disable it or 1 for the original. Shaders computing haze from raw distance can still apply it. |

## Community

For more ports, questions, discussion and help join the [Discord](https://discord.gg/Z7pbJ2unX).
