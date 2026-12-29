"""A 3x4 keypad module for the window in the top part: plate plus 12 tapered keycaps, and where their labels go."""
import math
from usbc import tri, quad

def rounded(cx, cy, w, h, r, n=4):
    pts = []
    for qx, qy, a0 in ((1, 1, 0), (-1, 1, 90), (-1, -1, 180), (1, -1, 270)):
        ox, oy = cx + qx*(w/2 - r), cy + qy*(h/2 - r)
        for i in range(n + 1):
            a = math.radians(a0 + 90*i/n)
            pts.append((ox + r*math.cos(a), oy + r*math.sin(a)))
    return pts

def prism(T, lo, hi, z0, z1):
    """Lower outline lo at z0 to upper outline hi at z1, capped on top."""
    cx = sum(p[0] for p in hi)/len(hi); cy = sum(p[1] for p in hi)/len(hi)
    for i in range(len(lo)):
        j = (i+1) % len(lo)
        mx, my = (lo[i][0]+lo[j][0])/2 - cx, (lo[i][1]+lo[j][1])/2 - cy
        quad(T, (*lo[i], z0), (*lo[j], z0), (*hi[j], z1), (*hi[i], z1), (mx, my, 0.3))
        tri(T, (cx, cy, z1), (*hi[i], z1), (*hi[j], z1), (0, 0, 1))

LAYOUT = [['1', '2', '3'], ['4', '5', '6'], ['7', '8', '9'], ['*', '0', '#']]

def keypad(x0=-53.5, x1=-7.5, y0=-15.0, y1=42.0, plate_z=1.0, pitch=13.5, cap=11.0, top=9.6, height=1.75):
    T, labels = [], []
    plate = [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]
    prism(T, plate, plate, -2.0, plate_z)
    cx, cy = (x0+x1)/2, (y0+y1)/2
    for r, row in enumerate(LAYOUT):          # row 1 (1 2 3) at +y, * row at -y, by the LED
        for c, key in enumerate(row):         # column 1 (1 4 7 *) on the port side, -x
            kx, ky = cx + (c-1)*pitch, cy + (1.5-r)*pitch
            prism(T, rounded(kx, ky, cap, cap, 1.5), rounded(kx, ky, top, top, 1.2), plate_z, plate_z+height)
            labels.append(((kx, ky, plate_z+height), key))
    return T, labels
