# Better First Person

Press the configured menu key (default `F7`) in a world to open the combined
camera profile, offset, and options screen. Select a profile and adjust its
forward/back, left/right, and up/down offsets from -3 to +3 blocks; changes are
previewed immediately, and the slider values are the actual offsets. On upgrade
from config versions 7-13, saved adjustments and their previous baseline are
combined to preserve the current camera positions; old Elytra, Bow, and
Crossbow template values are updated automatically. Use the mouse wheel to
scroll through the settings.
Accent color and the menu shortcut are on the same screen.
To rebind the menu shortcut, select its key control and press the key you want
(including keys such as Enter, Backspace, and Page Up/Down); the key is captured
directly rather than typed. Profiles are grouped into General, View Angle,
Movement, and Item Use. Changes are saved automatically when the menu closes.
Settings are stored in
`mods/FirstPersonBody/config/config.json`.

This is not intended to provide feature parity with the Java First-person Model
mod. Use it only with a backed-up LeviLauncher instance.

The mod is enabled by default. To turn it off, set `enabled` to `false` in
`mods/FirstPersonBody/config/config.json`, then restart the client.

## Build

On Windows, run from this directory:

```powershell
xmake f -y -p windows -a x64 -m release --target_type=client
xmake
```

The mod is displayed as `Better First Person`. Its internal output folder and
DLL remain `FirstPersonBody` to preserve compatibility with existing installs.
The client mod is generated under `bin/FirstPersonBody/`.

## Install

The single GitHub release ZIP contains the mod files at its root for
LeviLauncher and also inside `FirstPersonBody/` for Lip. Install through either
manager. For manual installation, extract the archive and copy its
`FirstPersonBody/` folder into the LeviLamina instance's `mods/` directory.
Back up the instance first and remove the mod if the client crashes or renders
incorrectly. The mod and bundled resource pack are installed together; do not
import the standalone `.mcpack`. The pack is activated globally and may
conflict with other packs that replace the player render controller. If an
older FirstPersonBody pack is already active in a world, remove that old entry
once.
