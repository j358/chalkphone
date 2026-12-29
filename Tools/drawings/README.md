# Line drawings of the phone

Redraws the Help page's pictures from the case's STL parts ([`Hardware/Case`](../../Hardware/Case)). It uses plain Python 3 with no packages.

```sh
python3 Tools/drawings/views.py            # about 25 s
```

This writes `ports.svg` and `phone.svg` into `Source/Frontend/src/assets/help/`, and `port_side_iso.svg` into the current folder (`--out DIR` puts it elsewhere).

| File | What it does |
|---|---|
| `stl.py` | Reads binary STL |
| `draw.py` | Hidden‑line renderer. It draws only outlines and folds sharper than 30°, never the mesh's triangles, and hides edges behind the body with a z‑buffer. It also places labels and text lying on a surface. Output is SVG |
| `usbc.py`, `keypad.py`, `lightpipe.py` | Parts that aren't in the case's meshes: the two USB‑C sockets, the 3×4 keypad and the LED light pipe. They're approximate, for pictures only, not for printing or fit checks |
| `views.py` | Positions those parts in the case and sets the views and labels |

The socket positions and keypad sizes are estimates from the case's openings and from photos. Change them in `views.py` and `keypad.py`.
