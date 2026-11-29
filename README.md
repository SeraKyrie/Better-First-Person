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
crosshair overlay with offset `[0, -5]`, and match the reference camera presets with
smooth 0.3-second transitions. Looking down in normal movement shifts the
camera 0.4 blocks forward horizontally, with vertical movement from that offset
limited to 0.1 blocks. Regular swimming uses the Normal profile; sprint-swimming
uses the Swimming profile. Creative flight uses the Normal, Looking down, or
Looking up profile according to view direction. Gliding uses the Elytra profile.
Camera collision checks use a ray from the camera center and keep the camera
position in sync with its view matrix. Collision is enabled by default and can
be toggled in the settings menu; disabling it allows offsets to pass through
blocks. The existing
look-down camera offset is preserved while local-player render dithering is
disabled in that pose. First-person head visibility no longer depends on
camera distance, preventing gliding camera movement from revealing the head.
Camera offsets are clipped before solid blocks. Drawing a bow shifts the camera
0.6 blocks left and 0.5 blocks backward; holding a crossbow raises it 0.3 blocks.

Press the configured menu key (default `F7`) in a world to open the mouse-driven camera settings menu. The menu
uses a native game screen for cursor focus, so mouse movement should not rotate
the camera while it is open. Click the arrows to choose a profile, drag the
forward/back, left/right, and up/down sliders to adjust its position from -3 to
+3 blocks, click the header's `Block: ON/OFF` control to toggle collision, and
click the menu-key control to rebind the shortcut. Profiles cover normal,
looking down/up, sneaking, swimming, elytra, bow, and crossbow. Changes are saved
to `mods/FirstPersonBody/config/config.json`.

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
