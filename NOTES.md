# VaporVisor notes

JUCE VST3 / CLAP / AU convolution reverb made from Numinous960 1.0.2, Fabled480 and Sublime7: the same DSP, post-chain and window, playing any Vapor set.

## Layout

- `src/concert7/` Concert7's DSP as in Sublime7, with one addition: `designIR` and `prepareSourceTake` take a stop check, so a long program can be left at once.
- `src/vapor/` the generator from Vapor (`setinfo.h` finds the description in a data file).
- `src/visor/SetInfo.*` the description of a set, `SetFiles.*` finding, opening, removing (`SetFiles`) and bringing in (`SetImporter`) set files, `Library.*` the programs of one set.
- `src/visor/SetDownload.*` the public sets and their downloads, one at a time, kept as `<name>.irpack.download` until complete and checked. On Linux libcurl is loaded only when it is needed.
- `src/visor/SetCatalog.*` the list of public sets, see below.
- `src/visor/VaporSource.*` one take (`VaporBank`) and takes 2 to 8 in the background (`VaporTakes`). `VaporPack.*`, `PackBuilder.*` the `.irpack` file.
- `src/plugin/` processor, parameters, shared state, editor glue. `src/gui/` the window.
- `patches/` changes to the libraries, applied by CMake at configure time: CLAP surround ports, and on Linux an arrow as JUCE's normal cursor instead of whatever the host window shows (check: `tools/cursor_check.c`).
- `resources/sets/*.vset` the descriptions of Vapor7, Vapor480 and Vapor960, built in because the published files carry none: `[u32 JSON length][zlib JSON]`.
- `tools/title.py` draws the title outlines into `src/gui/title.inc` (needs fonttools and uharfbuzz).

## List of public sets

`https://chmaha.github.io/vapor/sets.json`, in the `vapor` repository as `docs/sets.json`. It is read when Get Sets opens, at most every 10 minutes, and kept as `sets.json` beside the settings. `resources/sets/sets.json` is the same file, built in for the first start without a connection.

A new public set: publish its release with the pack, then add an entry to `docs/sets.json` and push. VaporVisor needs no new version. Copy the file to `resources/sets/` with the next one.

- `format`: 1. Players ignore a file with another number and keep the list they have, so change it only for a new address.
- `sets`, in the order shown: `id` (as in the pack's description), `name` (also the file name), `about` (one line), `path` (`<release tag>/<file>.irpack` under the releases of `chmaha/vapor`, nowhere else), `bytes`, `sha256`, `programs`, and optionally `needs` (the oldest VaporVisor that can play it; older ones, from 1.2.0, say so and offer no download).
- An entry with anything missing or odd is left out. `bytes` and `sha256` must be those of the published file, or every download is refused.

## Program ids

`<set id>/<program id>`, for example `vapor960/062ccee9`. Sessions, preset files and the start program store it. A set without a description has the id `file-<file name>`, so renaming such a file makes it another set.

## Data file with a description

    [the data file as it was]
    [zlib JSON]
    [u32 packed length][u32 JSON length][u32 CRC-32]["VSETINFO"][the last 4 bytes of the original file]

Numbers are little endian. The CRC-32 covers everything before it. The last 4 bytes are the Adler-32 that readers of the plain format expect at the end, so older players still open the file. A file without the block is checked by its Adler-32 alone.

The JSON:

- `format`: 1.
- `set`: `id`, `name`, `version`, `dataSum` (CRC-32 of the original file), `packSum` (the sum an `.irpack` of this set carries), `packBytes`, `level` (dB for the whole set), `referenceRate`, `defaultPreset`, `sections` (`name`, `colour` with `dark` and `light`), and optionally `decayRange`, `earlyPatterns` (`presets`: 32 ids; `level`: `match` or `preset`) and `start` (`motionSpin`, `motionWander`, `motionDepth`).
- `presets`: `id`, `key` (the name in the data file), `section`, `number`, `name`, `decay` (s), and optionally `level` (dB), `pattern`, `start` (values of the controls), `lowBand` and `nonlinear`.

## IR pack

    "IRPACK01" HEAD PROG ... PROG INDX [META] [i64 position of INDX]["IRPACK01"]

Each block is `[4 letters][i64 length][u32 CRC-32][content]`. `META` is optional and holds the description as in a `.vset` file. A pack is used with a data file only if its sum matches the data and the program names.

## Import

`SetImporter` copies to `<name>.new` in the own folder, checks the copy (every block of a pack, the checksum of a data file, then opening it) and renames it. Anything that fails is deleted. The original is never touched. `SetFiles::remove` only moves files in the own folder to the trash.

## Where sets are found

The folders `VaporVisor`, `Sublime7`, `Fabled480` and `Numinous960` in the user's data folder and the system's. A data file and a pack with the same id are one entry. `SetFiles` keeps every opened set in memory for all instances, and `openAll` opens the rest in the background when a window opens.

## Checks

Build `VaporVisorDev`, then run it with `HOME` and `XDG_DATA_HOME` set to scratch folders, so your own settings and sets stay as they are:

- `empty --work <folder>`: no set installed. This one runs on every release build.
- `python3 tools/download_check.py <VaporVisorDev> <Vapor480.irpack> <Vapor960.irpack> <work folder>`: the set list against a local server: reading, refusing and keeping the list, queue, stop, carry on, lost connection, damaged and missing file. One run at a time: VaporVisor allows one download per user.
- `online --work <folder> [--set vaporplaces]`: the public list, and one set downloaded from GitHub.
- `files <data> --work <folder> [--pack <file>]`: damaged files, import, sessions, automation, removal, pack alone and together. The work folder must hold a file named `vaporvisor-check`.
- `switching --work <folder>`: time to switch between the sets in the scratch data folder, and the memory they take.
- `decays <data> --work <folder>`: every program shows its own decay time, also after quick changes and with audio stopped. Use a file without a description and one with.
- `plain <data>`: a data file without a description. `build <data> [--out <pack>]`: size estimate, and a whole pack compared with its data.
- `plugin` (with Vapor480 or Vapor960 first in the list: its ducker check needs a long "Large Hall"), `gui`, `surround`, `sursweep --quick`, `weave`, `eq`, `motion`, `live`, `blocks`, `vst3 --path <file>`: need a set in the scratch data folder. `motion` expects one that starts with Motion on, such as Vapor960. With a pack beside the data file they finish in seconds.

## Installers

`.github/workflows/release.yml` builds Linux (ubuntu-22.04), Windows (windows-2022, NSIS) and macOS (macos-15, universal, `.pkg`) on a pushed tag `v*` and uploads them to a draft release; a manual run keeps them as workflow artifacts. `installer/package.sh linux|windows|macos <Release artefacts> <out>` makes one installer, `installer/release.sh` the local fallback from cross builds. All carry LICENSE.txt, THIRD_PARTY_NOTICES.md, licences/ and the manual, and no set. Uninstalling leaves the user's sets.

## Website and manual

`docs/index.html` is the GitHub Pages site. Its pictures come from `vaporvisor-dev site` and `vaporvisor-dev pictures`, turned into WebP by `tools/pictures.py`. `docs/manual/manual.src.html` + `manual.css` -> `sh tools/manual.sh` (WeasyPrint) -> `docs/VaporVisor-Manual.pdf`.
