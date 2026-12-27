#!/bin/sh
# VaporVisor installer for Linux
# Copyright (C) 2026 chmaha, GPL-3.0-or-later

set -e

version="@VERSION@"
mode=user
action=install

usage()
{
    cat <<EOF
VaporVisor $version installer

Run it from the unpacked folder.

  sh $0              install for this user (~/.vst3, ~/.clap, ~/.local/share/VaporVisor)
  sh $0 --system     install for all users (/usr/lib/vst3, /usr/lib/clap, /usr/share/VaporVisor), run with sudo
  sh $0 --uninstall  remove a user install (add --system to remove a system install)
  sh $0 --help       show this text
EOF
}

for arg in "$@"; do
    case "$arg" in
        --system) mode=system ;;
        --user) mode=user ;;
        --uninstall) action=uninstall ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown option: $arg"; usage; exit 1 ;;
    esac
done

if [ "$mode" = system ]; then
    vst3_dir=/usr/lib/vst3
    clap_dir=/usr/lib/clap
    data_dir="/usr/share/VaporVisor"
    if [ "$(id -u)" -ne 0 ]; then
        echo "A system install needs root: sudo sh $0 $*"
        exit 1
    fi
else
    vst3_dir="$HOME/.vst3"
    clap_dir="$HOME/.clap"
    data_dir="${XDG_DATA_HOME:-$HOME/.local/share}/VaporVisor"
fi

if [ "$action" = uninstall ]; then
    rm -rf "$vst3_dir/VaporVisor.vst3" "$clap_dir/VaporVisor.clap" \
           "$data_dir/LICENSE.txt" "$data_dir/THIRD_PARTY_NOTICES.md" \
           "$data_dir/VaporVisor Manual.pdf"
    rmdir "$data_dir" 2>/dev/null || true
    echo "VaporVisor removed from $vst3_dir and $clap_dir"
    sets="${XDG_DATA_HOME:-$HOME/.local/share}/VaporVisor"
    if [ -d "$sets" ]; then echo "The sets you added are still in $sets. Delete that folder if you no longer want them."; fi
    exit 0
fi

here=$(cd "$(dirname "$0")" && pwd)
if [ ! -f "$here/VaporVisor.clap" ] || [ ! -d "$here/VaporVisor.vst3" ]; then
    echo "Run install.sh from the unpacked VaporVisor folder"
    exit 1
fi

mkdir -p "$vst3_dir" "$clap_dir" "$data_dir"
rm -rf "$vst3_dir/VaporVisor.vst3"
cp -R "$here/VaporVisor.vst3" "$vst3_dir/"
cp "$here/VaporVisor.clap" "$clap_dir/"
for f in LICENSE.txt THIRD_PARTY_NOTICES.md "VaporVisor Manual.pdf"; do
    if [ -f "$here/$f" ]; then cp "$here/$f" "$data_dir/"; fi
done

echo "VaporVisor $version installed:"
echo "  VST3    $vst3_dir/VaporVisor.vst3"
echo "  CLAP    $clap_dir/VaporVisor.clap"
echo "  manual  $data_dir/VaporVisor Manual.pdf"
echo
echo "VaporVisor comes without reverbs. Download a set from https://github.com/chmaha/vapor/releases"
echo "and drop its .irdata file on the window."
