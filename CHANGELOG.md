# Changelog

All notable changes to Better First Person will be documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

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
