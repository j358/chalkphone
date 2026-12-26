"""A USB-C receptacle as triangles: shell ring, inner walls, cavity back and tongue. Opening faces -x."""
import math

def stadium(cy, cz, w, h, n=10):
    r = h / 2; pts = []
    for i in range(n + 1):  # right end (+y), from bottom to top
        a = -math.pi/2 + math.pi * i / n
        pts.append((cy + w/2 - r + r*math.cos(a), cz + r*math.sin(a)))
    for i in range(n + 1):  # left end (-y), from top to bottom
        a = math.pi/2 + math.pi * i / n
        pts.append((cy - w/2 + r + r*math.cos(a), cz + r*math.sin(a)))
    return pts

def tri(out, a, b, c, hint):
    u = [b[i]-a[i] for i in range(3)]; v = [c[i]-a[i] for i in range(3)]
    n = (u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0])
    out.append((a, b, c) if sum(n[i]*hint[i] for i in range(3)) >= 0 else (a, c, b))

def quad(out, a, b, c, d, hint):
    tri(out, a, b, c, hint); tri(out, a, c, d, hint)

def socket(x0, cy, cz, depth=7.0, cavity=3.2):
    T = []
    outer = stadium(cy, cz, 8.94, 3.26); inner = stadium(cy, cz, 8.24, 2.56)
    P = lambda x, p: (x, p[0], p[1])
    for i in range(len(outer)):
        j = (i + 1) % len(outer)
        quad(T, P(x0, outer[i]), P(x0, outer[j]), P(x0, inner[j]), P(x0, inner[i]), (-1, 0, 0))     # front ring
        mo = ((outer[i][0]+outer[j][0])/2 - cy, (outer[i][1]+outer[j][1])/2 - cz)
        quad(T, P(x0, outer[i]), P(x0, outer[j]), P(x0+depth, outer[j]), P(x0+depth, outer[i]), (0, mo[0], mo[1]))
        quad(T, P(x0, inner[i]), P(x0, inner[j]), P(x0+cavity, inner[j]), P(x0+cavity, inner[i]), (0, -mo[0], -mo[1]))
    c = (x0+cavity, cy, cz)
    for i in range(len(inner)):
        tri(T, c, P(x0+cavity, inner[i]), P(x0+cavity, inner[(i+1) % len(inner)]), (-1, 0, 0))     # cavity back
    # Tongue: 6.6 wide, 0.7 thick, from the cavity back to 0.9 mm inside the opening.
    xa, xb, ya, yb, za, zb = x0+0.9, x0+cavity, cy-3.3, cy+3.3, cz-0.35, cz+0.35
    V = lambda x, y, z: (x, y, z)
    quad(T, V(xa, ya, za), V(xa, yb, za), V(xa, yb, zb), V(xa, ya, zb), (-1, 0, 0))
    quad(T, V(xa, ya, zb), V(xa, yb, zb), V(xb, yb, zb), V(xb, ya, zb), (0, 0, 1))
    quad(T, V(xa, ya, za), V(xa, yb, za), V(xb, yb, za), V(xb, ya, za), (0, 0, -1))
    quad(T, V(xa, ya, za), V(xa, ya, zb), V(xb, ya, zb), V(xb, ya, za), (0, -1, 0))
    quad(T, V(xa, yb, za), V(xa, yb, zb), V(xb, yb, zb), V(xb, yb, za), (0, 1, 0))
    return T
