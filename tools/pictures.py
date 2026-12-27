# VaporVisor website pictures: python3 tools/pictures.py <folder written by "vaporvisor-dev site"> [<folder written by "pictures">]
# Copyright (C) 2026 chmaha, GPL-3.0-or-later

import os, sys
from PIL import Image

out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'docs', 'img')
FOLD, TOP = 42, 618


def save(im, *path):
    file = os.path.join(out, *path)
    os.makedirs(os.path.dirname(file), exist_ok=True)
    im.convert('RGB').save(file, 'WEBP', quality=88, method=6)


for colour in sorted(os.listdir(sys.argv[1])):
    for name in sorted(os.listdir(os.path.join(sys.argv[1], colour))):
        im = Image.open(os.path.join(sys.argv[1], colour, name))
        name = os.path.splitext(name)[0]
        if name.startswith('panel-'):
            im = im.crop((FOLD, TOP, im.width, im.height))
        save(im, colour, name + '.webp')
for folder in sys.argv[2:]:
    for name in ('empty', 'drop', 'pack', 'first'):
        file = os.path.join(folder, name + '.png')
        if os.path.exists(file):
            save(Image.open(file), 'window', name + '.webp')
