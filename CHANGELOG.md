# Changelog

## 1.2.1 (2027-01-01)

- Vapor6000 and VaporVelvet are no longer offered. If you have them, they still play.

## 1.2.0 (2026-12-31)

- **New sets appear by themselves.** **Get Sets** now reads its list from the Vapor website each time you open it, so a new set needs no new version of VaporVisor. Without a connection it shows the last list it had.
- Five new sets: Vapor6000, VaporVelvet, VaporImpossible, VaporHalls and VaporPlaces.
- The list scrolls, with the mouse wheel or the bar beside it, and the set list on the left scrolls to the set that plays.
- Every download is also compared with the checksum in the list.

## 1.1.1 (2026-12-30)

- **Get Sets** now has a **Remove** button beside each set you have. It moves the files to the trash, after asking, as the cross in the set list does.
- **Open Folder** in the same window shows the folder with your sets.

## 1.1.0 (2026-12-30)

- New: get your sets in the window. **Get Sets** lists Vapor7, Vapor480 and Vapor960 with a **Download** button for each. You can stop and carry on later, queue several, and keep playing meanwhile.
- Sets are now IR packs, which load much faster than the small `.irdata` files. Data files and projects made with them still play. Building an IR pack in the plugin is gone: download it instead.
- Fixed: on Linux, the mouse pointer could keep the host's shape inside the window, such as REAPER's trim or fade cursor.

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
