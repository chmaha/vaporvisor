#!/bin/sh
# VaporVisor installer for macOS
# Copyright (C) 2026 chmaha, GPL-3.0-or-later

here=$(cd "$(dirname "$0")" && pwd)
plugins="$HOME/Library/Audio/Plug-Ins"
data="$HOME/Library/Application Support/VaporVisor"

echo "VaporVisor @VERSION@"
echo "Installing VST3, CLAP and Audio Unit into $plugins"
echo "and the manual into $data"
echo

set -e
mkdir -p "$plugins/VST3" "$plugins/CLAP" "$plugins/Components" "$data"
for p in "VST3/VaporVisor.vst3" "CLAP/VaporVisor.clap" "Components/VaporVisor.component"; do
    rm -rf "$plugins/$p"
    cp -R "$here/$(basename "$p")" "$plugins/$p"
    xattr -dr com.apple.quarantine "$plugins/$p" 2>/dev/null || true
done
for f in LICENSE.txt THIRD_PARTY_NOTICES.md "VaporVisor Manual.pdf"; do
    if [ -f "$here/$f" ]; then cp "$here/$f" "$data/"; fi
done
killall -9 AudioComponentRegistrar 2>/dev/null || true

echo "Done. Rescan plug-ins in your host."
echo "VaporVisor comes without reverbs: download a set from https://github.com/chmaha/vapor/releases"
echo "and drop its .irdata file on the window."
echo "To remove VaporVisor, delete the three VaporVisor plug-ins above. The folder $data also holds the sets you added."
