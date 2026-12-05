# Better First Person

A client-only LeviLamina mod by SeraKyrie. It makes the local player model
visible in first person and hides the head only in that view.

The client mod makes the local player model visible in first person. It
bundles the resource pack from `FirstPersonBody-ResourcePack/` under the
standard `resource_packs/FirstPersonBody/` directory inside the mod. LeviLamina
discovers and activates packs in this directory automatically, so users do not
need to import a separate `.mcpack`. The bundled render-controller rules allow
head visibility in UI previews; legacy and V2 renderer hooks suppress local-player
head parts, their descendants, and head bones only during first-person play. UI
actor passes bypass that suppression and restore any pending V2 head state before
rendering.
The native render path also temporarily overrides dynamic head/helmet
visibility rules for the local player, then restores them after rendering so
third-party player controllers can be handled without changing UI passes.
Native hooks keep the local player model rendered, suppress the vanilla
first-person hand/item pass to avoid duplicate held items, add a 10x10 HUD
crosshair overlay with offset `[0, -5]`, and apply per-profile camera offsets
with smooth 0.3-second transitions. Fresh-config offsets are: Default, 0.40
forward; Looking Down, 0.50 forward and 0.10 up; Looking Up, 0.10 up;
Crouching, 0.40 forward and 0.10 up; sprint-swimming, 0.75 forward; Elytra,
2.10 forward and 0.30 down; Bow, -0.40 left/right; Crossbow, 0.30 up and 0.40
forward, with left/right at zero. Regular swimming uses the Normal profile;
sprint-swimming uses the Swimming profile.
Creative flight uses the Normal, Looking Down, or Looking Up profile according
to view direction. Gliding uses the Elytra profile.
Camera offsets apply directly without block collision or clamping, so they can
place the camera inside terrain. The view and pick rays start at the
interpolated player position plus the interpolated vanilla camera offset and
applied mod-camera offset, and follow the rendered camera direction. This keeps
the block outline aligned with the offset view. Camera-offset view and pick rays add 2.5 blocks to their
normal range; native game or server validation may still reject farther
interactions. Split-control block breaking uses the recent camera pick target
for its start, continue, and stop calls. The existing
look-down camera offset is preserved while local-player render dithering is
disabled in that pose. First-person head visibility no longer depends on
camera distance, preventing gliding camera movement from revealing the head.
Forward and left/right slider values are applied as full horizontal block
distances rather than shrinking with camera pitch.
Drawing a bow offsets the camera -0.4 on the left/right axis; holding a
crossbow raises it 0.3 blocks and moves it 0.4 forward.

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

Copy the `FirstPersonBody` output folder into the LeviLamina instance's
`mods` directory. Back up the instance first and remove the mod if the client
crashes or renders incorrectly. The mod and its bundled resource pack are
installed together; do not import the standalone `.mcpack`. The pack is
activated globally and may conflict with other packs that replace the player
render controller. If an older FirstPersonBody pack is already active in a
world, remove that old entry once.

To install through LeviLauncher, open the instance's **Mods** page, select
**Manage Mods**, then **Import ZIP** and choose the client ZIP. Its root
`manifest.json` is the LeviLamina mod manifest; the resource-pack manifest is
nested under `resource_packs/FirstPersonBody/`.

The GitHub release also provides a Lip-specific ZIP with a top-level
`FirstPersonBody/` folder. Lip uses that asset to install the mod into
`mods/FirstPersonBody/`; use the root-manifest ZIP for LeviLauncher imports.
