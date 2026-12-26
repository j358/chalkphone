"""A light pipe in the LED hole: a cylinder standing slightly proud of the top, with a domed cap."""
import math
from usbc import tri, quad

def lightpipe(cx=-42.5, cy=-27.5, r=3.1, z0=0.2, z1=2.5, dome=1.1, n=32, rings=6):
    T = []
    R = (r*r + dome*dome) / (2*dome)                 # sphere through the rim and the apex
    circle = lambda rad, z: [(cx + rad*math.cos(2*math.pi*i/n), cy + rad*math.sin(2*math.pi*i/n), z) for i in range(n)]
    lo, hi = circle(r, z0), circle(r, z1)
    for i in range(n):
        j = (i+1) % n
        quad(T, lo[i], lo[j], hi[j], hi[i], (math.cos(2*math.pi*(i+.5)/n), math.sin(2*math.pi*(i+.5)/n), 0))
    prev = hi
    a_rim = math.asin(r / R)
    for k in range(1, rings + 1):
        a = a_rim * (1 - k / rings)
        ring = circle(R*math.sin(a), z1 + dome - R*(1 - math.cos(a)))
        for i in range(n):
            j = (i+1) % n
            if k < rings: quad(T, prev[i], prev[j], ring[j], ring[i], (0, 0, 1))
            else: tri(T, prev[i], prev[j], ring[0], (0, 0, 1))
        prev = ring
    return T
