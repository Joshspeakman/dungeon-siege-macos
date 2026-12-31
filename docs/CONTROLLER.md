# Controllers

Any controller macOS supports (Xbox, PlayStation, Switch Pro, MFi) plays the ordinary game. The rules, monsters, items,
party and saves are the same as with the mouse. Turn it off with the launch window's **Options: Controller**. The
names below are the Xbox ones.

| | In the world | With a game window open (inventory, shop, options) | Front-end menus |
|---|---|---|---|
| Left stick | Walks the selected characters, relative to the camera; while the game is paused, the pointer | Pointer | Pointer |
| Right stick | Pointer | Pointer | Pointer |
| A | Left click: attack, talk, pick up | Left click | Left click |
| B | Escape (the game's menu) | Escape | Escape |
| X | Drink Health Potion | Right click | Right click |
| Y | Drink Mana Potion | Drink Mana Potion | |
| LB, RB | Turn the camera | Turn the camera | |
| LT, RT | Zoom out, in | Zoom out, in; scroll in the journal, load, save and options windows | |
| D-pad left, right | Previous, next party member | the same | |
| D-pad up | Quick Weapon Select | the same | |
| D-pad down | Collect Loot | the same | |
| Left stick pressed | Map | the same | |
| Right stick pressed | Select the whole party | the same | |
| Menu | Pause | Pause | Escape |
| View | Inventory | Inventory | |
| View and Menu held for 1.5 s | Quit the game | the same | the same |

The mouse, trackpad and keyboard work at the same time. The buttons follow the game's own key settings (Options > Input):
Inventory moved to another key is still on View. A command with no key, or only one with Ctrl, Alt or Shift, does nothing
on the controller.

Every selected character walks: the first one leads and the others keep beside and behind it. The leader walks exactly
where the stick points, at the game's walking speed, and stops when the stick is let go. Where the way is blocked it
slides along the wall or rail, and it stops when the stick points straight at one. Attack, talk or pick up with A while walking, and the walk waits until that is
done or the stick is turned well away.

## How it works

- `recomp/host/controller.h` reads the controller 250 times a second while one is connected, and sends the game key and
  mouse messages through the same functions the keyboard and mouse use. The keys come from the game's
  `Keys/current.gas`, or from the defaults in its `config/input_bindings.gas` when that file doesn't exist.
- `recomp/runtime/win32/pad.c` does the walking, once a frame at `WorldTime::Update`. The game only knows "move to a
  place", so while the stick is held each character is ordered to a place up to 4.5 m ahead (`GoMind::RSMove`, the order a
  click on the ground gives), and letting go gives the game's Stop (`GoMind::RSStop`). For the leader the ground ahead is
  looked at first (`SiegeEngine::AdjustPointToTerrain`, `AIQuery::IsAreaWalkable`), so that it is only sent where it can
  go in a straight line.
- The engine takes up a new order at the end of the stretch it is walking, up to a quarter of a second later, and plays
  each order as a curve that starts slowly. With an order every few steps that would show as jerks. So the leader's place
  is worked out here each frame, from the stick and the engine's speed for that character, and the engine's plan follows
  close behind it (`GoFollower::Update`). The companions walk the engine's plan at an even speed. Around a new order the
  plan's speed can be anything up to three times the character's own, so the walk and the legs go by the character's own.
- The triggers set the zoom speed in `recomp/runtime/win32/hooks.c`, in place of the zoom keys, eased in and out.
- `recomp/runtime/win32/camera.c` steadies the camera, with the mouse too. The game averages the camera's last 20 places
  and notes one every 1/60 s, which at 60 or 120 frames a second falls unevenly; here they are noted every frame.
  The game also moves the camera by the party's place of the frame before. With frames of unequal length the characters
  then hop to and fro on the screen and look doubled, so the camera is given the party's place in the same frame, right
  after it has moved (`GoParty::Update`). `DS_STOCK_CAMERA=1` keeps the game's own.
- With no controller connected, or with the setting off (`DS_CONTROLLER=0`), the controller and walking code doesn't run.

Test mode (`DS_TEST=1`) has script commands that stand in for a controller: `stick:x,y` and `rstick:x,y` (percent, y up,
held until the next one) and `pad:buttons,frames` (`PAD_*` bits of `recomp/runtime/win32/pad.h`). `DS_PADLOG=1` logs
every order, the game window that is open, and where the first party member is; `DS_PADLOG=2` also logs every frame of its
walk.
