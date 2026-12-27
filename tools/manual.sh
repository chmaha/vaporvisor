#!/bin/sh
# VaporVisor PDF manual: docs/manual/manual.src.html -> docs/VaporVisor-Manual.pdf (needs WeasyPrint)
# Copyright (C) 2026 chmaha, GPL-3.0-or-later

set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
version=$(sed -n 's/^project(VAPORVISOR VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
weasyprint=${WEASYPRINT:-weasyprint}
html="$root/docs/manual/manual.html"
sed "s/@VERSION@/$version/g" "$root/docs/manual/manual.src.html" > "$html"
"$weasyprint" "$html" "$root/docs/VaporVisor-Manual.pdf"
rm -f "$html"
echo "$root/docs/VaporVisor-Manual.pdf"
