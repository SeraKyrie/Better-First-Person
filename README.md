# Better First Person

A client-only LeviLamina mod by SeraKyrie. It makes the local player model
visible in first person and hides the head only in that view.

The v1.1.27 package was a diagnostic build that forced the local player's 3D9
headless layer in every view. The v1.1.28 candidate used the render pass's
first-person variable, which did not select the headless geometry in testing.
The v1.1.29 candidate instead supplies the actual camera perspective to the
player's Molang variables and uses it to select headless geometry only for
local first-person rendering; this still needs in-game confirmation.

The client mod makes the local player model visible in first person. It
bundles the resource pack from `FirstPersonBody-ResourcePack/` under the
standard `resource_packs/FirstPersonBody/` directory inside the mod. LeviLamina
discovers and activates packs in this directory automatically, so users do not
need to import a separate `.mcpack`. The 3D9 Skin Layer source lives inside
`FirstPersonBody-ResourcePack/` for easier source uploads; the build still
packages it as a separate resource pack. The bundled render-controller rules allow
head visibility in UI previews; legacy and V2 renderer hooks suppress local-player
head parts, their descendants, and head bones only during first-person play.
Temporary V2 render-controller changes request the engine's visibility rebuild
both when applied and restored. UI actor passes bypass that suppression and
restore any pending V2 head state before rendering.
The native render path also temporarily overrides dynamic head/helmet
visibility rules for the local player, then restores them after rendering so
third-party player controllers can be handled without changing UI passes.
The mod bundles a separate, modified copy of the authorized 3D9 Skin Layer
resource pack with its Default Wide and Default Slim subpacks. Its 3D layer
render controllers explicitly hide all 53 head and hat bones during gameplay
first person and restore them in third person and UI previews. The original
3D9 pack in the instance is not changed. Select the matching Wide or Slim
subpack in the bundled 3D9 pack. For reliable priority and to avoid duplicate
player definitions, deactivate the separate unmodified 3D9 pack while using
the bundled copy; the original pack files remain untouched.
At startup, BFP detects the Actions & Stuff pack by its manifest UUID and
adds only the required geometry aliases, render-controller references, and
first-person variable to its installed `entity/dtr.json`. Existing A&S
animations and other fields are preserved. Before the first edit for each
A&S version, BFP saves a sibling
`dtr.json.bfp-original-<version>` backup. If the pack files are not writable,
BFP logs the error and leaves them unchanged. Removing BFP does not automatically
restore the backup; restore it manually if you want to undo the compatibility
patch.
The bundled player entity selects the headless 3D layer controller in local
first person and the ordinary layer controller in third person and UI previews;
a Default Wide fallback is provided if no subpack is selected.
First person uses a dedicated 3D9 geometry without the head mesh; third-person
and UI rendering retain the original geometry.
Native hooks keep the local player model rendered, suppress the vanilla
first-person hand/item pass to avoid duplicate held items, add a 10x10 HUD
crosshair overlay with offset `[0, -5]`, and apply per-profile camera offsets
with smooth 0.3-second transitions. Fresh-config offsets are: Default, 0.40
forward; Looking Down, 0.50 forward and 0.10 down; Looking Up, 0.10 up;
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
the block outline aligned with the offset view. Block placement uses the camera
ray's block and face when they differ from the game's original target. Its
world-space hit point is used for local item interaction and converted to
block-local coordinates in the outgoing placement transaction. Original data is
preserved when the targets match or when a vanilla top-face hit would otherwise
become a side-face placement on a different block. Side faces on the same block
follow the camera ray, and the camera placement ray is constrained to the
player's configured interaction reach, capped at five blocks.
Camera-based block selection is capped to the same reach.
The outgoing placement transaction uses the same camera target snapshot as the
local interaction; if that predicted camera placement fails, the original
vanilla hit is retried.
Camera-offset view and pick rays add 2.5 blocks to their normal range; native
game or server validation may still reject farther
interactions. Split-control block breaking uses the recent camera pick target
for its start, continue, and stop calls, locking the selected target for the
duration of a break, stopping the previous target to clear stale crack progress
before restarting on another block while the attack button remains held. It
avoids a vanilla-target fallback while camera offsetting is active. The existing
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
