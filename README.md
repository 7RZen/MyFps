# MyFps

MyFps is a single-player first-person shooter prototype built with Unreal Engine 5.8. It focuses on fast movement and weapon handling, using the QuantumCharacter model and a three-weapon starting loadout.

## Features

- **Movement:** run, tactical sprint, walk, crouch, crawl/prone, jump and double jump.
- **Sliding:** start slides while moving quickly; slide start speed is boosted by 50%, with the slide tuned for 50% more travel than the original slide profile.
- **Weapons:** start with a pistol, rifle and grenade launcher; switch between them at any time.
- **Aiming and handling:** aim by raising the weapon, or holster and draw it without losing the selected weapon.
- **Impact sight:** with a weapon drawn, the cyan diamond marks its predicted first hit, including the grenade launcher's arc. A small white cross is a center reference when there is no on-screen impact; normal shot spread still applies.
- **Ammunition:** finite magazines with unlimited reserve ammunition. Normal and explosive ammo modes are available; explosive ammo deals double damage, fires at twice the rate, and takes twice as long to reload.
- **Wrist computer:** press Tab to raise the left arm and check health, the selected weapon, magazine count, ammo type and weapon status on the translucent display. Press Tab again to lower it.
- **Impacts:** pistol and rifle bullets show a small fiery visual on surface impacts. Explosive-ammo impact visuals scale with their increased damage.
- **Post Office guards:** guards patrol and investigate gunshots or nearby footsteps. They need a clear view in their forward field of vision to shoot. Walking and staying low make less noise than running.

## Keyboard and mouse

| Input | Action |
| --- | --- |
| W / A / S / D | Move |
| Mouse movement | Look |
| Left Shift (hold) | Tactical sprint |
| Left Alt (hold) | Walk |
| Left Ctrl (hold) | Crouch |
| Z | Toggle crawl/prone |
| C | Slide (requires sufficient movement speed) |
| Space | Jump; release and press again in the air to double jump |
| Left mouse button | Fire; hold for automatic weapons |
| Right mouse button (hold) | Aim |
| 1 / 2 / 3 | Select pistol / rifle / grenade launcher |
| H | Holster or draw the selected weapon |
| R (tap) | Reload the selected weapon |
| R (hold for 0.5 seconds) | Toggle normal/explosive ammo for the selected weapon |
| Tab | Raise or lower the wrist computer |

## Run the project

Open `MyFps.uproject` with Unreal Engine 5.8 and play the first-person level in the editor.
