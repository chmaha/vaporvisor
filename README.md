# VaporVisor

**A free true stereo and surround convolution reverb that plays every Vapor set**, VST3 and CLAP (plus AU on macOS), for Linux, macOS and Windows. Choose your sets in the window: it downloads them for you.

![VaporVisor](docs/img/vaporvisor.png)

**[Website](https://chmaha.github.io/vaporvisor/)** · **[PDF manual](https://chmaha.github.io/vaporvisor/VaporVisor-Manual.pdf)**

[Vapor](https://chmaha.github.io/vapor/) sets are collections of reverb programs, every sample of them generated: there are no recordings inside. Each set is one file, an IR pack.

**Weave: convolution that is never the same twice.** Every program has eight takes that differ slightly. Weave moves between them, early reflections and tail together, crossfading to a random one each second. It is always on; Low CPU turns it off.

## Get a set

VaporVisor comes without reverbs. The first time you open it, it lists the sets: click **Download** beside the ones you want. You can stop a download and carry on later, and play one set while the next arrives. **Get Sets** below the set list opens the list again. New sets appear there by themselves: opening the list looks for them on the Vapor website.

Or download a file in your browser and drop it on the window:

| Set | Programs | Sound | IR pack |
|---|---|---|---|
| **Vapor7** | 221 | Halls, plates, rooms, chambers, ambiences and spaces, modelled on the Bricasti M7 | [1.4 GB](https://github.com/chmaha/vapor/releases/download/vapor7-1.0/Vapor7.irpack) |
| **Vapor480** | 94 | Halls, plates, rooms, ambiences and wild spaces, modelled on the Lexicon 480L | [683 MB](https://github.com/chmaha/vapor/releases/download/vapor480-1.0/Vapor480.irpack) |
| **Vapor960** | 115 | Halls, chambers, plates, ambiences, real places and effect spaces, based on measurements of 960L impulses | [519 MB](https://github.com/chmaha/vapor/releases/download/vapor960-1.0/Vapor960.irpack) |
| **Vapor6000** | 105 | Halls, rooms, live rooms, clubs, plates, springs and effects, clear and natural, in the vein of the TC Electronic System 6000 | [672 MB](https://github.com/chmaha/vapor/releases/download/vapor6000-1.0/Vapor6000.irpack) |
| **VaporVelvet** | 105 | Lush halls, chambers, plates and rooms, inspired by the sound of classic Lexicon hardware | [557 MB](https://github.com/chmaha/vapor/releases/download/vaporvelvet-1.0/VaporVelvet.irpack) |
| **VaporImpossible** | 105 | Spaces that could not exist: blooms, reversed rooms, moving walls, broken time, strange materials and endless tails | [2.1 GB](https://github.com/chmaha/vapor/releases/download/vaporimpossible-1.0/VaporImpossible.irpack) |
| **VaporHalls** | 70 | Concert halls, opera houses, churches and cathedrals, built from their published measurements | [562 MB](https://github.com/chmaha/vapor/releases/download/vaporhalls-1.0/VaporHalls.irpack) |
| **VaporPlaces** | 42 | Halls, churches, tombs, tunnels, factories and outdoor places, modelled on open recordings from OpenAIR (CC BY 4.0) | [255 MB](https://github.com/chmaha/vapor/releases/download/vaporplaces-1.0/VaporPlaces.irpack) |

- **Dropped files** are copied to VaporVisor's own folder and checked from end to end. A damaged or incomplete file is refused.
- **Sets from [Sublime7](https://github.com/chmaha/sublime7)** and from the retired players Fabled480 and Numinous960 are found by themselves and played where they are.
- **Any other Vapor file** plays too. If it carries no description, VaporVisor works out decay times, loudness and early patterns by itself.

### Sets as data files

Until version 1.0, sets were small `.irdata` files, and VaporVisor generated each program when you chose it. These files still play, and so do your projects. The IR pack holds the same programs ready made: the sound is the same and they load much faster. To get it, open **Get Sets** and click **Download**.

## Controls

- **Decay Time**, 0.02 to 30 s, with low and high multipliers. It starts at the program's own time; double-click to return to it.
- **Early / Late** balance, 32 early-reflection **patterns**, separate roll-offs, and pre-delay with tempo sync.
- **Very Low Freq**: the reverb below about 80 Hz (Off, -20 to +10 dB).
- **Delay** copies feeding the late reverb, free or synced to the tempo.
- **Ducker** on the tail or the whole reverb, from the main input or the sidechain.
- **Motion**: Spin, Wander and Depth add slow random movement to the tail. Depth at 0 turns it off.
- **Master Equaliser**: lo cut, three shelf/bell bands and hi cut.
- **Surround** from quad and 5.1 up to 9.1.6, with a decorrelated reverb for each speaker pair.
- Preset files, a dark and a light theme, colours that follow the set, program automation, and Large Blocks, Low CPU and Half Rate modes.

## Download and install

Get the installer for your system from the [Releases](https://github.com/chmaha/vaporvisor/releases) page.

| System | Installer | Plugins go to | Your sets are kept in |
|---|---|---|---|
| Linux | `VaporVisor-<version>-linux-x86_64.tar.gz`: unpack it and run `./install.sh` in the folder (add `--system` with sudo for all users, `--uninstall` to remove) | `~/.vst3`, `~/.clap` | `~/.local/share/VaporVisor` |
| macOS | `VaporVisor-<version>-macos.pkg` (universal, Apple silicon and Intel) | `/Library/Audio/Plug-Ins/VST3`, `CLAP`, `Components` | `~/Library/Application Support/VaporVisor` |
| Windows | `VaporVisor-<version>-windows-x64.exe` | `C:\Program Files\Common Files\VST3`, `CLAP` | `%LOCALAPPDATA%\VaporVisor` |

The macOS and Windows installers are not signed by Apple or Microsoft, so the system warns the first time:

- **macOS:** if the installer is blocked, open *System Settings → Privacy & Security* and click **Open Anyway** next to the message about VaporVisor, or clear the download flag in Terminal first: `xattr -d com.apple.quarantine ~/Downloads/VaporVisor-*-macos.pkg`.
- **Windows:** "Windows protected your PC" → **More info** → **Run anyway**.

## Building

    git clone --recursive https://github.com/chmaha/vaporvisor
    cd vaporvisor
    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build --target VaporVisor_VST3 VaporVisor_CLAP

[NOTES.md](NOTES.md) covers the layout, the file formats and the checks. Changes are listed in [CHANGELOG.md](CHANGELOG.md).

## Credits and licence

VaporVisor is by chmaha and builds on Sublime7, Fabled480 and Numinous960 by chmaha. It is free software under the GNU General Public License, version 3 or later ([LICENSE](LICENSE)).

The convolution engine, decay rebuilding, roll-offs and delay are based on [Concert7](https://github.com/pschopen/concert7) by pschopen. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the rest.

VaporVisor and the Vapor sets are not affiliated with or endorsed by Bricasti, Lexicon or Harman.

Claude generated some of this code.
