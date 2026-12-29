"""Redraw the Help page's line drawings from the case's STL parts.

    python3 Tools/drawings/views.py [--out DIR]

Writes ports.svg (the port edge, labelled) and phone.svg (from above) into the Help page's assets, and
port_side_iso.svg (the port edge at an angle) into DIR, by default the current directory.
"""
import argparse, os
from stl import load
from draw import render
from usbc import socket
from keypad import keypad
from lightpipe import lightpipe

ROOT = os.path.normpath(os.path.join(os.path.dirname(__file__), '..', '..'))
CASE = os.path.join(ROOT, 'Hardware', 'Case')
ASSETS = os.path.join(ROOT, 'Source', 'Frontend', 'src', 'assets', 'help')

# Sockets sit on the board (its top at the parts' joint, z = -8) in the port notch (y -44 to -23).
# Seen from the port side, +y is on the left: the handset socket is the one nearer the middle of the phone.
X0, Z = -60.5, -8 + 3.26 / 2
HANDSET, POWER = -28.5, -38.5

if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--out', default='.', help='where port_side_iso.svg goes')
    out = ap.parse_args().out
    top, bot = load(os.path.join(CASE, 'case-top.stl')), load(os.path.join(CASE, 'case-bottom.stl'))
    keys, keylabels = keypad()
    parts = [top, bot, socket(X0, HANDSET, Z) + socket(X0, POWER, Z), keys, lightpipe()]
    texts = [(p, (1, 0, 0), (0, 1, 0), k, 6) for p, k in keylabels]
    render(parts, 180, 0, os.path.join(ASSETS, 'ports.svg'), W=1600, pady=190,
           labels=[((X0, HANDSET, Z), 'Handset', -160, -150), ((X0, POWER, Z), 'Power and setup', 160, -150)])
    render(parts, -120, 55, os.path.join(ASSETS, 'phone.svg'), W=1600, texts=texts)
    render(parts, -150, 28, os.path.join(out, 'port_side_iso.svg'), W=1600, texts=texts, pady=150,
           labels=[((X0, HANDSET, Z), 'Handset', -120, 250), ((X0, POWER, Z), 'Power and setup', 60, 250)])
