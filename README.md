# Umbra

An external overlay for THE FINALS on Linux.

It reads the game's memory from a separate process, draws a transparent
click-through window on top of it, and provides an aim assist and a triggerbot.
Nothing is injected into the game and nothing is ever written back; the tool
reads memory and moves the mouse, and that is all.

Built from scratch on Linux: every game offset in this repository was derived by
observing the running process, not copied from a published SDK dump.






https://github.com/user-attachments/assets/858e94f2-762b-4c26-877f-fb490e66e42b




---

## Requirements

* Rust 1.95+ and Cargo for the egui overlay
* libX11, CMake 3.16+, a C++17 compiler and OpenGL 3.3+
* **X11 or XWayland.** Pure Wayland will not work: the overlay needs XShape for
  click-through and global hotkey polling, and Wayland deliberately gives an
  external process neither. Any desktop is fine; X11 is the requirement, not
  a particular DE.
* The game running under Proton or Wine, with a composited X11 or XWayland window

**Arch / CachyOS**

```bash
sudo pacman -S --needed base-devel cmake rust libx11 libxkbcommon-x11
```

**Ubuntu 24.04+ / Debian 13+**

```bash
sudo apt install build-essential cmake cargo rustc libx11-dev libxkbcommon-x11-0
rustc --version                          # 1.95 or newer
```

[REQUIREMENTS.md](REQUIREMENTS.md) covers the rest, including kernel headers for the module, Secure Boot, `ptrace_scope`, and how to
verify a working setup.

### Tested on

```
CachyOS                kernel 7.1.2-3-cachyos, built with clang 22.1.6
KDE Plasma 6.7.2       Wayland session, overlay running through XWayland
                      CMake 4.3.4, GCC 16.1.1
Intel UHD + RTX 4060   game under Proton, Windowed
```

Two parts of that are worth calling out, because they are the awkward cases:

* **It is a Wayland session.** The overlay does not run on Wayland natively and
  it does not need to: the game runs under XWayland and so does the overlay, and
  X11 click-through and hotkeys work normally inside it. If you are on Wayland,
  this is the configuration that works.
* **The kernel is clang-built**, which is unusual and is what the module's
  toolchain detection exists for. On a GCC kernel the module takes the other
  branch, which is the common case but the less exercised one here.

This is the development machine, so it is the only configuration actually
verified. Other distributions, desktops and GCC-built kernels are expected to
work and are untested.

---

## Build

```bash
chmod +x build.sh run.sh   # a zip download drops the executable bit
./build.sh                 # configure and build
./build.sh clean           # from a fresh build directory
```

The binary is written to `build/TheFinals`.

CMake stores the absolute source path in its cache, so a build directory
carried across a move or rename stops working. `build.sh` notices and
reconfigures on its own, so moving the project is not something you have to
think about.

---

## Kernel module (optional, stealthier)

`kmod/` builds a small module that makes the tool considerably quieter on the
system. It is entirely optional: without it everything still works, using the
userspace fallbacks noted below.

* **Memory reads** go through `access_process_vm()` in kernel space, so
  `ptrace_scope` does not apply. The tool needs no `sudo`, nothing has to attach
  to the game, and yama does not have to be loosened for the whole system.
* **Mouse input** is injected into the real pointer instead of a virtual uinput
  device. Without the module the tool must create one, and a virtual input
  device is enumerable: it shows up in `/proc/bus/input/devices` for anything
  that cares to look. With the module there is no extra device at all.

```bash
cd kmod && make
sudo insmod suite_kmod.ko
```

A module must be built with the same compiler as the kernel it loads into. The
Makefile reads that from the kernel's own config and sets the toolchain itself,
so plain `make` is correct on a GCC kernel and on a clang one alike:

```
  kernel   7.1.2-3-cachyos
  toolchain clang (LLVM=1)
```

Override with `make LLVM=0` or `make LLVM=1` if it ever guesses wrong. If the
kernel headers are missing it says so and prints the install command for your
distribution.

With Secure Boot enabled an unsigned module will not load: sign it, disable
Secure Boot, or simply skip the module.

Load it **before** starting the tool; the backend is chosen once, at startup.

After an update that changes `kmod/`, the module that is loaded is still the
old one. With the tool closed, build it again and swap it:

```bash
cd kmod && make
sudo rmmod suite_kmod
sudo insmod suite_kmod.ko
```

Confirm which backend is live in the menu, or in the log:

```
[mem] kernel backend: /dev/suite_kmod
[vmouse] kernel injection into the real pointer
```

Unload with `sudo rmmod suite_kmod`.

---

## Run

Use windowed mode if fullscreen bypasses your compositor. Hyprland can
display the overlay above a composited fullscreen window.

The overlay finds the game's window and matches its position and size,
rechecking as you go, so it follows the window if you move or resize it, and
adapts to any resolution.

On Hyprland, Umbra registers a temporary no-blur rule for its own window
before mapping it. The overlay follows the game to its workspace without
switching your view. Closing the overlay removes the rule. On other X11
desktops it follows the focused client and hides when you switch away.

Each launch prints the path to a private `build/umbra-focus-*.log` file.
It records focus changes, pointer crossings, menu input, workspace visibility,
tracking failures and the existing gain pause/resume messages. X11 reports
some pointer crossings with `GRAB` or `UNGRAB` mode. A cursor constraint
can also change without a crossing, so the absence of those events is
inconclusive. The log does not record keystrokes or pointer coordinates.

```bash
./run.sh                # finds the game PID by itself
./run.sh 12345          # or give it one
./run.sh -q             # quiet: a few status lines only, no update check
./run.sh --overlay-test # exercise the egui window on Xvfb without a game
```

Start it whenever you like, including at the menu. It re-resolves its objects
when a match begins or ends, so it does not need restarting between rounds.

On start it also asks GitHub whether a newer release is out, and if there is one
it says so, with a link. It never downloads or changes anything, and the tool
does not wait for the answer.

### Offline checks

Run `cmake -S . -B build -DBUILD_TESTING=ON`, `cmake --build build`, then
`ctest --test-dir build --output-on-failure`. The native tests use isolated
fixtures. Run `./run.sh --overlay-test` separately for Lua and Xvfb checks.

### Controls

Shortcuts require focus on the client or its open menu. Release a held key
and press it again after switching back.

| Key | Action |
|-----|--------|
| `INSERT` | Toggle the settings menu. While open, the overlay takes mouse clicks, and the aim assist, triggerbot and rapid fire stand down so the mouse is the menu's; while closed, clicks pass through to the game. |
| `HOME` | Toggle the aim assist. |
| `PAGE DOWN` | Mark the moment in `vis.log`, for a visibility verdict that looked wrong, and in `rapid.log`, for a shot that should not have come. |
| `End` | Quit even when the HUD is click-through. `Ctrl-C` in the terminal also works. |

Umbra saves changes to `settings.cfg` after three quiet seconds and on exit.
A failed autosave retries after three seconds. A crash can lose unsaved edits.
The last distinct version stays in `settings.cfg.bak`. An unchanged save leaves
the backup alone.

---

## Features

### ESP
<img width="872" height="539" alt="esp" src="https://github.com/user-attachments/assets/b46d1fd6-cf1a-4f23-967e-d86d5dbbebd7" />

Boxes, skeletons, names, health bars, distance and snaplines. Squads are drawn
in the colours the game gives them: your squad in its ally blue, every other
squad in the match colour it has as seen from your squad. Until `offsets.cfg`
has the squad colour keys, squads are told apart by their order instead. A
master opacity slider governs everything drawn.

The skeleton is composed from the mesh's own bone hierarchy, so it follows the
animation rather than approximating from a capsule.

The **outline** traces each player's own silhouette in their squad's colour, so
an arm held out, a crouch or a lean shows as it is, where a box only shows how
tall someone is. It comes from the mesh the game renders, posed on the live
skeleton, when the mesh's vertices can be read, and otherwise from tubes laid
along the bones and proportioned from that player's own build. Its width, and
how much colour fills the body, are set beside it in the ESP tab.

Spectators are left out. The game lists them with the players, but they carry
no health, so a box on one reads 0 HP, and the game never draws them, so there
is nothing to see or hit. A switch in the ESP tab shows them anyway. The sonar
and the off-screen pins never do, and the aim assist and triggerbot pass over
them unless told otherwise in the Aim tab.

### Off-screen indicators
<img width="910" height="528" alt="off-screen" src="https://github.com/user-attachments/assets/5b3b7413-eb4c-40ed-85cb-982086c60dd4" />

Anyone behind you, beside you or past the edge of the screen gets a pin along
the window's edge, in their squad's colour, pointing their way. In front
of you a pin points exactly where the player projects onto your view, through
the same projection as the ESP's boxes and lines. Behind you it goes by bearing,
so someone straight behind you is straight down and the pin holds still. Each
pin holds the player's class (L, M or H), with a band round its back for their
health, the distance behind it, and a small up or down marker when they are a
floor or more above or below you. Far pins are smaller and fainter.

With snaplines drawn from the crosshair (a switch beside Snaplines in the ESP
tab), every pin sits on its own player's line. Players in nearly the same
direction get their pins nudged apart, just far enough that neither the pins
nor their distances overlap.

Ring radius starts at its top, where the pins run along the window's border.
Lower, they sit on a ring around the crosshair instead, one that flattens
against the edges of the screen where it would cross them.

Inside a set distance the pin flickers neon green, faster the closer the player
gets, while its rim keeps the squad's colour. Radius, size, range, opacity, the
flicker distance and its slowest and fastest rates are all in the menu's
Off-screen tab. Opacity sets how solid the whole indicator is, flicker and text
included, and Far opacity how much of that the farthest pins keep.

### Sonar
<img width="754" height="289" alt="sonar" src="https://github.com/user-attachments/assets/c502f090-42d2-412e-8105-202913c3caf0" />

The radar is drawn inside the game overlay. Up is the direction you face,
and your marker stays at the centre.

* **Squad colours**, the same ones the ESP draws, so a squad reads the same in
  both. Squadmates and spectators are left out; the sonar is for what you
  cannot see.
* **Class letters** in each blip, L, M or H, or plain dots to read it at a
  glance.
* **Range** is centre to rim, in metres. Anyone past it is not drawn at all,
  so nothing piles up against the edge, and optional rings at a third and two
  thirds give the distance a scale.
* **Placement**: adjust Left, Top, Width and Height in the Sonar tab, then
  lock the placement. Position, size and opacity are remembered.

It has its own tab in the menu.

### Aim assist
<img width="797" height="702" alt="aim" src="https://github.com/user-attachments/assets/182280ef-5cde-4563-80af-490bb3216545" />

Pulls toward a target while the chosen mouse button is held.

* **Target selection**: a bias slider between "closest to me" and "closest to
  the crosshair", so you can take the player behind the nearest one by pointing
  at him. **Prefer low health** adds the health a player has left, weighed
  against the most any enemy in view can have, so the one fewest shots from
  dying is taken first. Off at 0.
* **Smoothing**: a divisor mode and an inertia (EMA) mode.
* **Stickiness**: keeps the current target unless a challenger is clearly
  better, instead of hopping between two enemies at similar angles.
* **Bone selection**: head, chest, body or legs, aimed at the real joint when
  the skeleton resolves.
* **Whole body**: aims at the body itself rather than at a point on it, the
  same body the triggerbot shoots at. While the crosshair is on it, the aim
  leaves it alone: your hand, the target's movement and the recoil all move it
  freely. Once it slides off, the aim brings it back by the shortest way, onto
  whichever part is nearest, and lets go once it is a set share of the way in
  (**Pull in**). While it is bringing it back it also turns at the speed the
  target is crossing your view, so a strafing player cannot outrun the pull.
  At range, parts thinner than a couple of pixels are left out as places to
  land, so it comes back onto the chest rather than a forearm. **Include legs**
  decides whether the legs count as body; without them it is the head, the
  torso and the arms, and the triggerbot, when it follows the aim, leaves the
  legs alone too. Any single part can be aimed at the same way with **Whole
  part, not a point**, and the body's size is the triggerbot's size scale, so
  where the aim lets go is where the trigger fires.
* **Prediction**: leads a moving target by its velocity. Without this the aim
  trails a moving head by a constant amount, because the position it was given
  is already a frame old by the time the mouse moves. For a shot that takes
  time to arrive, **Shot speed** leads it by its flight as well, timed to where
  the target will be; the triggerbot leads by the same, so it fires where the
  aim is pointing. A shot that drops on the way is led as if it flew straight.
* **Curved pull**: approaches the target on an arc rather than a straight line,
  since a dead-straight path is a shape no hand draws. Layers over either
  smoothing mode: it sets the shape of the path, smoothing still sets the rate.
  Lateral and vertical curvature, arc direction and a per-frame jitter are all
  adjustable, and the side can be left to chance: picked as each pull starts
  and kept until it ends. Off by default. (After Witschel and Wressnegger,
  EuroSec 2020.)
* **Hand noise**: a smoothed pull holds the point to the pixel, which no hand
  does. This moves the point the way a hand strays: a slow wander that always
  comes back (about 0.15 degrees), a faint 8 to 12 Hz shake that quietens while
  the aim is travelling, and noise on each move that grows with how hard it
  pushes. Layered on either smoothing, and on the curve. **Amount** scales all
  three. Off by default.
* **Land short, then correct**: on a new target the first move stops 3 to 8
  percent short of it, or one time in seven runs 2 to 8 percent past, and a
  correction takes it the rest of the way a little over half way through the
  time Fitts' law gives that distance; a quarter of the time a second one
  takes what the first missed. Nudges smaller than 20 pixels have nothing to
  miss and are left alone. Off by default.
* **Quick scope**: releases the aim the instant you fire, so a sniper's recoil
  is yours to ride rather than something the assist fights. It re-arms on the
  next ADS press, or after a delay if you set one. Needs the aim held on right
  mouse, since the shot has to be a different button from the aim.
* **Pause after a kill**: when the player the aim is pulling onto dies, the aim
  stops instead of moving on to the next closest one. It re-arms on the next
  press of the aim button, or after a delay if you set one. Off by default.
* **Main weapon only**, once `offsets.cfg` has the inventory keys: with a
  gadget, the specialization or anything else in the hand the aim lets go, so
  a throw or a placement goes where you point it. A switch shows the moment it
  begins, and on the way back the aim waits until the weapon is all the way
  out. Taking the weapon back out under a held button is not a fresh press, so
  it neither ends a pause after a kill nor re-arms a quick scope. Off by
  default.

### Triggerbot
<img width="910" height="404" alt="trigger" src="https://github.com/user-attachments/assets/f3b43775-d6e3-41c6-b5f9-bb093ab83bc5" />

Fires when the shot would land. A crosshair is a direction, not a dot, so the
test is the one the game itself runs: the line from the camera through the
crosshair, against the player's body.

* **The body** is the mesh the game draws, posed on the live skeleton, when its
  vertices can be read, and otherwise tubes laid along the bones, sized from
  each player's own hip-to-head length. Either way an arm held out is where it
  is, and the gap between someone's legs is a miss.
* With the aim assist **active**, it fires only on the player the aim is pulling
  toward, and only on the part it is aiming at.
* On its **own**, it fires on whoever the line reaches first: a chosen part
  (head, chest, body or legs), or anywhere on them.
* **Forgiveness is in pixels**, which is an angle, so a setting means the same
  thing point-blank and across the map.
* **Moving players are led** by the same prediction as the aim, since the pose
  being tested is already a frame or two old.
* **Arm delay** (after the button goes down), **reaction delay** (after the
  crosshair lands), **click duration** and **cooldown** are all adjustable.

### Rapid fire

For a gun that fires once a click, semi-automatic or worked by hand between
shots: hold the left mouse button, or the right or the middle one, and it
clicks the left for you until you let go.

* **Every click is one the game takes.** The game reads its buttons once a
  frame, and a press only counts as a new one if the button was up the frame
  before. So each half of a click, down and up, is held longer than one of the
  game's frames, as measured while it runs. That is what limits the rate: about
  19 clicks a second at 60 frames a second, the full 30 at 120. The menu says so
  when you ask for more.
* **Clicks a second**, and a **random delay** in milliseconds on top: each
  click comes earlier or later than the rate by an amount picked anew between
  two ends you set, since no finger keeps time like a metronome. Negative is
  earlier, and a click moved earlier is never let under what the game's frames
  allow.
* **Delay the first shot**: hold the button and the first click comes after a
  wait, the same every time, so that raising the sights does not fire at once.
* **Pause the aim between shots**: the aim lets go at each shot, so the kick is
  yours to ride, and is back a set time before the next shot. When it lets go
  and when it comes back are each moved by a pick of their own between two
  ends, earlier or later. Only the pull stops, so it comes back to the same
  target, and it goes by rapid fire's shots whichever button the aim is on.
* Each number has a slider and a box to type it into.
* The clicks stop with the button, though one already begun is finished, and
  none are sent while the menu is open. The triggerbot waits while it fires.
* **Main weapon only**, once `offsets.cfg` has the inventory keys: with a
  gadget, the specialization or anything else in the hand it does not click,
  and your own press goes through as it is. A switch shows the moment it
  begins, so the clicks stop before the weapon is even away, and on the way
  back they wait until it is all the way out. On by default; without the keys,
  or with the box unticked, it clicks for anything.
* **No shot of its own after the button is let go.** No click begins once the
  button is up. One that began a moment before cannot be taken back, since the
  game counts a press even when its release arrives in the same frame. And a
  switch that bounces on its way up, which the left button's reading would
  otherwise take for a second press, is not believed: a change back within
  25 ms is waited out, as the system itself does.
* **The log.** Each hold goes to `rapid.log` beside `settings.cfg`: how long
  the button was down, when every click began and how long it stayed down, and
  how long before the button was let go the last one began. `PAGE DOWN` marks
  a shot that should not have come.
* **Worked by the left button itself**, it needs the kernel module. A button
  the hand holds down is already down: a click put through the same mouse
  changes nothing, and a click from a second device is dropped for as long as
  the first has the button down. So the module keeps your own left press from
  the game for as long as rapid fire is on and the menu is closed, and the
  clicks go out through a second pointer, a uinput device, which unlike the
  module's own injection can be listed. It gives the button back by itself if
  the tool stops asking, so a tool that hangs or dies does not leave the
  button dead. While it is on, every left press is turned into clicks, outside
  the game as well, unless it is kept to the main weapon and the inventory
  keys are in: then only in a match, with the main weapon out. The right and
  the middle button need none of this.

Off by default.

### Visibility

The engine decides what to draw every frame and stamps each mesh with the time
it last drew it, so reading that stamp answers whether a player can be seen far
better than anything computed from outside: it is the same answer the game acted
on, occlusion, culling and blown-open walls included.

* **Frames, not time.** A stamp is the time of one frame, so a player is being
  drawn when their stamp belongs to one of the latest frames drawn: the newest
  stamp seen being written, or one of the two before it. Only stamps seen moving
  on count as frames, so what is left of a player being killed can never be
  one.
* **The game's own clock.** While nobody is drawn no stamp moves, and frames
  still pass. The world's clock, the one the stamps are written from, says so:
  it moves once a frame whoever is drawn, and stands still when the game does.
  So a stall hides nobody, where a clock run on by the wall called everyone on
  screen hidden for as long as it lasted. It is used while it keeps agreeing
  with the stamps being written; without it the wall clock stands in, with two
  frames of slack. The tolerance slider can add to either, never take away.
* **One frame is not being seen.** A mesh coming into view is drawn for one
  frame before the game has tested it against the walls, so turning toward a
  player behind a wall stamps them once. It takes two different frames' stamps
  to read as seen, which costs nothing when someone really steps out.
* **Out of view.** Someone outside your view cannot be on your screen, so a fresh
  stamp on them was drawn for something else, their shadow for one, and they
  count as hidden.
* **Steady.** A verdict has to hold for two passes before it changes, so a
  player in a doorway does not flicker between seen and hidden.
* **The line of sight.** The game draws a player whenever any sliver of the box
  it culls them by shows, so one who has just walked behind a wall stays drawn
  for a moment, and one on the floor above is drawn through the ceiling for as
  long as they stand there. With **Check the line of sight through the engine's
  PhysX scene** on, as it is by default, a ray goes from the camera to each
  player's head and another to their chest, through the game's own collision
  scene: the shapes the game itself traces against. A player with both rays
  stopped counts as hidden, and one with either clear as seen. Only a shape that
  blocks the game's visibility channel stops a ray, glass never does, and what
  the game no longer collides with, a wall blown open for one, no longer stops
  one. The rays run on threads of their own, and each player's are cast again
  every 25 to 40 ms. With the PhysX offsets missing from `offsets.cfg` the stamp
  decides alone, as before.
* **The log.** What it sees goes to `vis.log` beside `settings.cfg`: every
  player's stamps and verdict once a second, and at once each verdict that
  turns, each player leaving the list, each stall of the game, and each mesh
  drawn for a single frame. `PAGE DOWN` marks a moment that looked wrong, with
  everyone as they were and how many of the verdicts PhysX decided.

<img width="910" height="249" alt="visibility" src="https://github.com/user-attachments/assets/5f4dfb99-9d1b-4498-93db-89cb16cc9709" />

Players read as hidden are crossed out and faded, and the aim assist and
triggerbot can each be told to ignore them.

The stamp alone is conservative by nature, which is what the line of sight is
for. The game draws a player whenever their bounding box is not wholly hidden,
and that box is larger than the player, so someone just behind a corner or a
low wall can still read as visible, and occlusion lags a frame or two. The engine also keeps a second stamp meant for being drawn on
screen alone; the tool looks for it among the neighbouring fields, and the
Visibility tab says which stamp it is reading. With ray-traced lighting the
engine stamps every moving thing within 50 m every frame, walls or not; players
behind you that keep reading drawn give that away, and the Visibility tab says
so when it sees it.

---

## Offsets

Every game-specific address lives in `offsets.cfg`, read at startup from the
working directory or one level above it.

The tool **refuses to start without it**, or without the few offsets nothing
works without: the controller and pawn that point at each other, the player
list, each player's pawn, where a pawn stands, and a camera (the camera
manager's POV, or the controller's rotation). It names whichever are missing.

Every other offset belongs to one feature, and an empty one turns off only that
feature. The tool lists what is off when it starts. Nothing is left silently
zero, because a zero offset still reads something: the object's vtable pointer,
which for the squad is the same on every pawn, so every player looks like your
squadmate and the screen stays empty with no explanation.

The spectator flag can hide the whole lobby when it is wrong rather than empty,
so it is checked against the match while it runs, ignored when it contradicts
it, and the log says so. When players are listed but none is drawn, the log
says what removed them, squadmates included.

Some of the offsets describe the engine's object array rather than a member:
where the module keeps its address, the two keys that unscramble it, and how its
entries are laid out. With those the tool reads its way to the player and starts
at once. Without them it falls back to scanning the game's memory for the same
thing, which works but costs seconds at every start and again after each match.

A game update moves these. When that happens the tool starts but finds nothing.
Re-derive the offsets and copy the new `offsets.cfg` here. No rebuild is needed.

---

## Layout

```
README.md             this file
REQUIREMENTS.md       dependencies and how to install them
LICENSE               GPL-2.0
build.sh              build script
run.sh                launcher
banner.txt            startup banner
offsets.cfg           game offsets (required)
gobjects.code         the game's own instructions that reach the object array
CMakeLists.txt
src/
  main.cpp              entry point and overlay frame callback
  menu.cpp              settings controls for the egui menu
  sonar.cpp             the radar drawn inside the main overlay
  shared.hpp            sonar and menu data
  mem.hpp               process memory reads
  cheat.hpp             reader thread, entity list
  render.hpp            ESP drawing, aim assist, triggerbot
  offscreen.hpp         off-screen indicators
  outline.hpp           the outline: the body's mask and the edge traced round it
  body.hpp              a player's mesh, read once and posed on the live bones
  hitbox.hpp            the shot's line against tubes along the bones
  hand.hpp              the aim's hand noise and first reach
  fire.hpp              rapid fire: when each click goes down and comes up
  visibility.hpp        render stamps, which of them say what time it is, the view test
  drawn.hpp             what a character is drawn as: its mesh, or the prop it became
  physx_los.hpp         line of sight through the game's PhysX collision scene
  global.hpp            state shared between reader and render threads
  structs.hpp           engine types and world-to-screen projection
  skeleton.hpp          bone hierarchy composition
  settings.hpp          settings.cfg load and save
  vmouse.hpp, .cpp      mouse output
  x11_overlay.hpp, .cpp host window lookup and X11 input
  colors.hpp, hud.hpp   colours and rendering interface
overlay/src/            Rust X11 window, egui menu, HUD and Glow outline pass
  offsets.hpp           fixed engine layout constants
  runtime_offsets.hpp   offsets.cfg loader
  gobjects_direct.hpp   object array decoding
  gobjemu.hpp           runs the instructions in gobjects.code
test/
  hand_test.cpp         offline checks for hand.hpp
kmod/
  suite_kmod.c          kernel module: memory reads and mouse injection
  suite_kmod.h          shared ioctl contract
  Makefile
```

Umbra loads an existing local `settings.cfg` at startup. If the file is missing,
the first successful save creates it. Settings, backups, logs, and personal
calibration files stay local and are excluded from Git.

---

## Troubleshooting

**`offsets.cfg not found`**: run from the project directory, or keep the file
beside the binary.

**`offsets.cfg is present but incomplete`**: the offsets it names are zero. The
game has most likely updated; re-derive them.

**The HUD is missing.** Check that the client is mapped on the same X11 display
as Umbra. The overlay stays transparent until it can match the client bounds.
It requires an ARGB visual and a compositor for desktop transparency.

**The overlay takes clicks.** Press Insert to close the settings panel.
The X11 input region is empty while the panel is closed.


**Overlay in the wrong place, or clicks not passing through**: the overlay needs
X11. Under Wayland, force XWayland:

```bash
./run.sh  # Uses the XWayland DISPLAY assigned by the compositor.
```

**Game not found**: pass the PID directly. Under Proton the process is
`Discovery.exe` (`Discovery-d.exe` on older builds) and the correct thread is
`GameThread`.

**Nothing drawn during a match**: offsets are stale after a game update.

**Aim assist does nothing**: check that the menu reports a mouse backend. If
"visible only" is enabled and every enemy is behind cover, there is deliberately
no target.

**Kernel module will not build**: it must be compiled with the same toolchain as
your running kernel. On a clang-built kernel: `make LLVM=1`.

---

## A note on risk

This reads another process's memory and injects mouse input. It does not modify
the game, but using it in an online match is against the game's terms of service
and can cost you the account. That is your decision to make; make it knowingly.

---

## License

GNU General Public License, version 2. See [LICENSE](LICENSE).

You may use, study, modify and redistribute this. If you distribute a modified
version you must ship its source under the same licence, so everyone who
receives it keeps the same freedoms. There is no warranty.

GPLv2 rather than v3 deliberately: the kernel module in `kmod/` is a Linux
kernel module, the kernel is GPL-2.0-only, and `MODULE_LICENSE("GPL")` means
version 2. Licensing the whole project the same way keeps the userspace tool and
the module compatible with each other and with the kernel, with no split to
reason about.

Copyright © 2026 Ymsniper.
