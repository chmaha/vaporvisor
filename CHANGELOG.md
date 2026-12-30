# Changelog

## Unreleased

- A circle beside the preset name pulses while the IRs load.

## 1.0.2

- Fixed: in REAPER, the VST3 version could freeze for several seconds each time it was added or a project was opened while the audio device was closed or missing. The CLAP version was not affected there.

## 1.0.1

- Switching between sets is immediate. Before, the window froze for up to half a second each time.
- Fixed: if audio stopped during a program change, no other program was loaded until it ran again.
- Fixed: in sets without a description, Decay Time could keep the value of the previous program, or forget its own when the set was removed and added again.

## 1.0.0

- First release. VaporVisor plays every Vapor set, with the controls, Weave, Motion, Master Equaliser and surround of Sublime7, Fabled480 and Numinous960.
- **Set list** on the left: click a set to play it, fold the list away, remove sets you added.
- **Drop files** (`.irdata`, `.irpack`) on the window or choose them with Add File. They are checked from end to end and copied to VaporVisor's own folder.
- Sets installed with Sublime7, Fabled480 and Numinous960 are found by themselves.
- IR packs play with or without their data file, and can be built for any set.
- Sets without a description play too: decay times, loudness and early patterns are worked out.
