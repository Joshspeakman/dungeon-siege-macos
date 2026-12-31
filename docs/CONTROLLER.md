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
| LT, RT | Zoom out, in | Zoom out, in | |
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

Every selected character walks: the first one leads and the others keep beside and behind it. Where the way is blocked, a character slides along the wall
or rail. Attack, talk or pick up with A while walking, and the walk waits until that is done, the stick is let go, or it
is turned well away.

## How it works

- `recomp/host/controller.h` reads the controller 250 times a second while one is connected, and sends the game key and
  mouse messages through the same functions the keyboard and mouse use. The keys come from the game's
  `Keys/current.gas`, or from the defaults in its `config/input_bindings.gas` when that file doesn't exist.
- `recomp/runtime/win32/pad.c` does the walking, once a frame at `WorldTime::Update`. The game only knows "move to a
  place", so while the stick is held each character is ordered to a place up to 4.5 m ahead (`GoMind::RSMove`, the order a
  click on the ground gives). When the engine finds no way there, nearer places and then places to the sides are tried.
  Letting go gives the game's Stop (`GoMind::RSStop`).
- With no controller connected, or with the setting off (`DS_CONTROLLER=0`), neither runs.

Test mode (`DS_TEST=1`) has script commands that stand in for a controller: `stick:x,y` and `rstick:x,y` (percent, y up,
held until the next one) and `pad:buttons,frames` (`PAD_*` bits of `recomp/runtime/win32/pad.h`). `DS_PADLOG=1` logs
every order, the game window that is open, and where the first party member is.
