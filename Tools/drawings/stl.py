import struct, sys
def load(p):
    b = open(p, 'rb').read()
    n = struct.unpack_from('<I', b, 80)[0]
    assert len(b) == 84 + 50 * n, (len(b), n)
    tris = []
    for i in range(n):
        v = struct.unpack_from('<12f', b, 84 + 50 * i)
        tris.append((v[3:6], v[6:9], v[9:12]))
    return tris
if __name__ == '__main__':
    for p in sys.argv[1:]:
        t = load(p)
        pts = [q for tr in t for q in tr]
        lo = [min(q[i] for q in pts) for i in range(3)]; hi = [max(q[i] for q in pts) for i in range(3)]
        print(p.split('/')[-1], len(t), 'min', [round(x, 1) for x in lo], 'max', [round(x, 1) for x in hi])
