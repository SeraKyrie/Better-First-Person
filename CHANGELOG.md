# Changelog

All notable changes to Better First Person will be documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.2.2] - 2026-12-06

### Fixed

- Use the declared `HitDetectSystem` vtable order instead of compiler-dependent instruction scanning.

## [1.2.1] - 2026-12-06

### Fixed

- Resolve the hit-detection vtable slot so camera-offset first-person block targeting and mining work.

## [1.2.0] - 2026-12-06

### Changed

- Set the generated mod display name to Better First Person and synchronize release metadata.
- Package the GitHub release ZIP for both LeviLauncher and Lip installation layouts.

## [1.1.48] - 2026-12-06

### Changed

- Reverse the vertical slider label to "Down / up".
- Set the Looking Down vertical template to -0.10 and migrate unchanged old defaults.

## [1.1.47] - 2026-12-06

### Maintenance

- Remove temporary block-placement and split-control diagnostic logging; placement behavior is unchanged.

## [1.1.46] - 2026-12-06

### Fixed

- Keep the local camera placement target and outgoing transaction on the same captured ray result.
- Fall back to the original vanilla hit when camera-target placement prediction fails.

## [1.1.45] - 2026-12-06

### Fixed

- Cap camera-based block selection as well as placement to five blocks.
- Preserve the vanilla side target when the offset camera ray incorrectly hits a block's underside.

## [1.1.44] - 2026-12-06

### Fixed

- Cap camera-based block placement reach at five blocks; the game hit-detection range can be 1000 blocks.

## [1.1.43] - 2026-12-06

### Fixed

- Allow camera-selected side faces on the same block when switching from stacking to sideways placement.
- Bound camera placement raycasts to the player's configured interaction reach.
- Correct placement transaction diagnostic field labels.

## [1.1.42] - 2026-12-06

### Fixed

- Synchronize camera-selected placement targets into outgoing item-use transactions.
- Keep world-space hit positions for local item use and block-local click positions in transactions.

## [1.1.41] - 2026-12-06

### Changed

- Add bounded logs for native placement inputs, call results, and outgoing placement transactions.

## [1.1.40] - 2026-12-06

### Fixed

- Convert camera-ray hit positions from world coordinates to block-local coordinates before placement.

## [1.1.39] - 2026-12-06

### Fixed

- Preserve the original placement hit data when the camera ray selects the same block and face.

## [1.1.38] - 2026-12-06

### Fixed

- Preserve a vanilla top-face placement when the camera ray disagrees and would place on a side face.

## [1.1.37] - 2026-12-06

### Fixed

- Route block item-use placement through the block, face, and hit point selected by the camera-offset interaction ray.

## [1.1.36] - 2026-12-06

### Fixed

- Preserve the active camera-locked block when Creative mode repeats `startDestroyBlock` during a held attack.

## [1.1.35] - 2026-12-06

### Fixed

- Keep the initially selected camera block locked for the whole held-break action instead of retargeting on every changed pick result.

## [1.1.34] - 2026-12-06

### Fixed

- Preserve the selected camera target when the start-destroy hook is re-entered during a held-block retarget.

## [1.1.33] - 2026-12-06

### Changed

- Add a 100 ms target-stability delay before retargeting held block breaks.

## [1.1.32] - 2026-12-06

### Changed

- Write the A&S player JSON in place after creating its original-file backup, and attempt to restore the original contents if the write fails.

## [1.1.31] - 2026-12-06

### Fixed

- Run the A&S compatibility patch during mod loading, before the game begins enabling mods and loading world resources.
- Read string-form resource-pack versions when naming the original-file backup.

## [1.1.30] - 2026-12-06

### Added

- Add the BFP 3D9 geometry and render-controller references to the installed Actions & Stuff player entity at mod startup, preserving its existing animation data and creating a versioned original-file backup first.

## [1.1.26] - 2026-12-05

### Diagnostic

- Request V2 render-controller visibility rebuilds during temporary first-person suppression and restoration; this did not remove the 3D9 head layer.

## [1.1.27] - 2026-12-05

### Diagnostic

- Force the local player to use the 3D9 headless geometry in every view to identify whether the V2 renderer uses the bundled player controllers.

## [1.1.28] - 2026-12-05

### Changed

- Gate the local player's headless 3D9 geometry with the engine's `v.is_first_person` state so the regular 3D9 layer remains available in third person.

## [1.1.29] - 2026-12-05

### Changed

- Drive 3D9 headless-controller selection from a native Molang variable set from the actual local-player camera perspective, rather than the render pass's `v.is_first_person` value.

## [1.1.25] - 2026-12-05

### Diagnostic

- Trace local actor render-controller indices from V2 frame data alongside associated model-controller geometry references.

## [1.1.24] - 2026-12-05

### Diagnostic

- Trace 3D9 skinned-mesh group draw flags after V2 frame generation.

## [1.1.23] - 2026-12-05

### Diagnostic

- Trace local 3D9 mesh registrations and the first unmatched draw call after registration.

## [1.1.22] - 2026-12-05

### Diagnostic

- Trace individual skinned-mesh draw calls and their render-controller names for the local player's 3D9 layer geometries.

## [1.1.21] - 2026-12-05

### Diagnostic

- Trace actual draw calls for skinned-mesh groups belonging to the local player's 3D9 layer geometries.

## [1.1.20] - 2026-12-05

### Diagnostic

- Log V2 skinned-mesh groups that contain 3D9 head parts to verify whether they are separate from body groups.

## [1.1.19] - 2026-12-05

### Diagnostic

- Trace legacy and V2 first-person render callbacks, including head-part visibility flags before rendering.

## [1.1.18] - 2026-12-05

### Diagnostic

- Trace the geometry resolved by first-person player render controllers, including head-part names and suppression flags.

## [1.1.17] - 2026-12-05

### Fixed

- Include controller-referenced 3D9 geometry parts in first-person head suppression so generated `hat_*` bones are hidden too.

## [1.1.16] - 2026-12-05

### Diagnostic

- Log the active 3D9 render-controller values, referenced geometries, and head-layer bone counts once per session.

## [1.1.15] - 2026-12-05

### Fixed

- Hide the named 3D9 head bones using the engine first-person query, including the `hat_0` through `hat_5` mesh bones.

## [1.1.14] - 2026-12-05

### Fixed

- Gate the original and headless 3D9 controllers with the engine first-person query so only the headless geometry renders in first person.

## [1.1.13] - 2026-12-05

### Fixed

- Render first-person 3D9 body layers with a dedicated geometry that omits the head mesh, while keeping the original head geometry for third person and UI.

## [1.1.12] - 2026-12-05

### Fixed

- Hide all named 3D9 head-layer parts in first person, including generated `Line*` bones that were not matched by head/hat names.

## [1.1.11] - 2026-12-05

### Fixed

- Enable the full 3D9 layer controller in first person from the bundled player entity and provide a Default Wide controller fallback when no subpack is selected.

## [1.1.10] - 2026-12-05

### Fixed

- Bundle the 3D9 Skin Layer Default Wide and Slim resources and hide all 53 head/hat bones through their render controllers in first person.

## [1.1.9] - 2026-12-05

### Fixed

- Correctly apply 3D9 Skin Layer head visibility suppression to the original model-part visibility rules.

## [1.1.8] - 2026-12-05

### Fixed

- Explicitly suppress every 3D9 Skin Layer head bone in first person, including bones exposed by its wildcard-visible layer controller.

## [1.1.7] - 2026-12-05

### Added

- Support 3D9 Skin Layer's Default Wide and Slim subpacks in first person without modifying the original resource pack.

## [1.1.6] - 2026-12-05

### Fixed

- Stop the previous camera-selected block break before retargeting, clearing stale crack progress when the attack button remains held.

## [1.1.5] - 2026-12-05

### Fixed

- Restart block breaking on the newly camera-selected block when retargeting while the attack button remains held.

## [1.1.4] - 2026-12-05

### Fixed

- Allow camera-offset block breaking to retarget to a different camera-selected block while the attack button remains held.

## [1.1.3] - 2026-12-05

### Fixed

- Keep the camera-selected block target stable from the start through the end of a block-breaking action.
- Prevent camera-offset block-breaking from silently falling back to the vanilla target when the camera ray temporarily has no block result.

## [1.1.2] - 2026-12-05

### Fixed

- Made the single release ZIP compatible with both Lip and LeviLauncher by including the mod files at the archive root and in the `FirstPersonBody/` folder.

## [1.1.1] - 2026-12-05

### Changed

- Camera offset sliders now represent the actual offsets directly; no hidden per-profile baseline is used.
- Forward/back offsets retain their full horizontal distance at different camera pitch angles.
- Removed camera collision and offset clamping. The camera can now move through solid blocks.
- Updated the camera templates: Default 0.40 forward; Looking Down 0.50 forward and 0.10 up; Looking Up 0.10 up; Crouching 0.40 forward and 0.10 up; sprint-swimming 0.75 forward; Elytra 2.10 forward and 0.30 down; Bow 0 forward and -0.40 left/right; Crossbow 0.30 up, 0.40 forward, and 0 left/right.

### Fixed

- Migrated existing camera settings to direct offsets and updated legacy Elytra, Bow, and Crossbow template values without replacing unrelated custom axis values.
- Removed the camera-collision toggle from the settings menu and its saved configuration.
- Fixed the Lip release archive layout so the single release ZIP installs correctly through Lip.

## [1.0.0] - 2026-11-29

### Added

- Initial public release of Better First Person for LeviLamina Client.
- First-person player model visibility with head and headwear hidden in first person.
- Configurable camera profiles for movement, swimming, elytra, bow, and crossbow.
- In-game camera settings menu with adjustable offsets and a block-collision toggle.
- Kiw-inspired client-side profile and options screen with selectable accent colors.
- Combined profile, offset, and options controls in one scrollable screen; changes preview immediately and are saved when the screen closes.
- Press-to-bind menu hotkey capture, including special keyboard keys such as Enter, Backspace, and Page Up/Down.
- Bundled resource pack installed with the mod.

### Fixed

- Camera offset sliders now save values to the matching vertical, forward, and left axes.
- Profile selection and settings dropdowns support values returned as either indices or labels.
- Removed the profile name from the camera offset editor title.
