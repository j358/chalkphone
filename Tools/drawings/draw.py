"""Hidden-line drawing of STL meshes: silhouettes and creases only, as SVG."""
import math, sys
from stl import load

def build(tris):
    idx, verts, faces = {}, [], []
    for tr in tris:
        f = []
        for p in tr:
            k = tuple(round(c, 3) for c in p)
            if k not in idx: idx[k] = len(verts); verts.append(k)
            f.append(idx[k])
        if len(set(f)) == 3: faces.append(tuple(f))
    return verts, faces

def sub(a, b): return (a[0]-b[0], a[1]-b[1], a[2]-b[2])
def cross(a, b): return (a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0])
def dot(a, b): return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]
def unit(a):
    l = math.sqrt(dot(a, a)) or 1.0
    return (a[0]/l, a[1]/l, a[2]/l)

def render(parts, az, el, out, W=1600, crease=30, pad=40, labels=(), padx=None, pady=None, texts=()):
    # View: camera looks along -forward; screen x right, y up.
    a, e = math.radians(az), math.radians(el)
    fwd = (math.cos(e)*math.cos(a), math.cos(e)*math.sin(a), math.sin(e))  # from object towards camera
    right = unit(cross((0, 0, 1), fwd)) if abs(fwd[2]) < 0.999 else (1, 0, 0)
    up = cross(fwd, right)
    meshes = []
    for tris in parts:
        V, F = build(tris)
        P = [(dot(v, right), dot(v, up), -dot(v, fwd)) for v in V]  # z: larger = farther
        N = [unit(cross(sub(V[b], V[a_]), sub(V[c], V[a_]))) for a_, b, c in F]
        meshes.append((V, F, P, N))
    xs = [p[0] for m in meshes for p in m[2]]; ys = [p[1] for m in meshes for p in m[2]]
    px_, py_ = padx if padx is not None else pad, pady if pady is not None else pad
    s = (W - 2*px_) / (max(xs) - min(xs)); H = int((max(ys) - min(ys)) * s + 2*py_)
    sx = lambda p: (px_ + (p[0] - min(xs)) * s, py_ + (max(ys) - p[1]) * s, p[2])
    proj = lambda v: sx((dot(v, right), dot(v, up), -dot(v, fwd)))
    INF = float('inf'); Z = [[INF]*W for _ in range(H)]
    # Z-buffer of the front faces.
    for V, F, P, N in meshes:
        S = [sx(p) for p in P]
        for f, n in zip(F, N):
            if dot(n, fwd) <= 0: continue
            (x0, y0, z0), (x1, y1, z1), (x2, y2, z2) = S[f[0]], S[f[1]], S[f[2]]
            d = (y1-y2)*(x0-x2) + (x2-x1)*(y0-y2)
            if abs(d) < 1e-12: continue
            for y in range(max(0, int(min(y0, y1, y2))), min(H-1, int(max(y0, y1, y2))+1)+1):
                for x in range(max(0, int(min(x0, x1, x2))), min(W-1, int(max(x0, x1, x2))+1)+1):
                    px, py = x + 0.5, y + 0.5
                    l0 = ((y1-y2)*(px-x2) + (x2-x1)*(py-y2)) / d
                    l1 = ((y2-y0)*(px-x2) + (x0-x2)*(py-y2)) / d
                    l2 = 1 - l0 - l1
                    if l0 < -1e-6 or l1 < -1e-6 or l2 < -1e-6: continue
                    z = l0*z0 + l1*z1 + l2*z2
                    if z < Z[y][x]: Z[y][x] = z
    def visible(x, y, z):
        xi, yi = int(x), int(y)
        far = -INF
        for yy in range(max(0, yi-1), min(H, yi+2)):
            for xx in range(max(0, xi-1), min(W, xi+2)):
                if Z[yy][xx] > far: far = Z[yy][xx]
        return z <= far + 0.8
    cos_c = math.cos(math.radians(crease)); paths = []
    for V, F, P, N in meshes:
        S = [sx(p) for p in P]
        edges = {}
        for i, f in enumerate(F):
            for j in range(3):
                k = tuple(sorted((f[j], f[(j+1) % 3])))
                edges.setdefault(k, []).append(i)
        for (u, v), fs in edges.items():
            front = [dot(N[i], fwd) > 0 for i in fs]
            if len(fs) != 2: keep = any(front)
            elif front[0] != front[1]: keep = True                       # silhouette
            elif front[0]: keep = dot(N[fs[0]], N[fs[1]]) < cos_c       # crease
            else: keep = False
            if not keep: continue
            a_, b = S[u], S[v]
            steps = max(1, int(math.hypot(b[0]-a_[0], b[1]-a_[1]) / 0.7))
            run = []
            for t in range(steps + 1):
                q = t / steps
                p = (a_[0] + (b[0]-a_[0])*q, a_[1] + (b[1]-a_[1])*q, a_[2] + (b[2]-a_[2])*q)
                if visible(*p): run.append(p)
                else:
                    if len(run) > 1: paths.append((run[0], run[-1]))
                    run = []
            if len(run) > 1: paths.append((run[0], run[-1]))
    with open(out, 'w') as o:
        o.write(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}">'
                f'<rect width="100%" height="100%" fill="white"/><g stroke="#1f2937" stroke-width="2" stroke-linecap="round" fill="none">')
        for p, q in paths:
            o.write(f'<line x1="{p[0]:.1f}" y1="{p[1]:.1f}" x2="{q[0]:.1f}" y2="{q[1]:.1f}"/>')
        o.write('</g>')
        # Text lying on a surface: origin, the text's right and up directions (unit vectors), size in mm.
        for origin, u, v, text, size in texts:
            if dot(cross(u, v), fwd) <= 0.2: continue       # edge-on or facing away
            O = proj(origin)
            if not visible(*O): continue
            U = proj(tuple(origin[i] + u[i] for i in range(3))); Vp = proj(tuple(origin[i] + v[i] for i in range(3)))
            a, b, c, d = U[0]-O[0], U[1]-O[1], -(Vp[0]-O[0]), -(Vp[1]-O[1])
            t = {'*': '\u2731'}.get(text, text)
            o.write(f'<text transform="matrix({a:.4f} {b:.4f} {c:.4f} {d:.4f} {O[0]:.1f} {O[1]:.1f})" text-anchor="middle" '
                    f'dominant-baseline="central" font-family="Inter, Helvetica, Arial, sans-serif" font-size="{size}" '
                    f'font-weight="600" fill="#1f2937">{t}</text>')
        for point, text, dx, dy in labels:
            x, y, _ = proj(point)
            tx, ty = x + dx, y + dy
            anchor = 'end' if dx < 0 else 'start'
            o.write(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="5" fill="#2563eb"/>'
                    f'<line x1="{x:.1f}" y1="{y:.1f}" x2="{tx:.1f}" y2="{ty:.1f}" stroke="#2563eb" stroke-width="2.5"/>'
                    f'<text x="{tx + (-10 if dx < 0 else 10):.1f}" y="{ty + 10:.1f}" text-anchor="{anchor}" '
                    f'font-family="Inter, Helvetica, Arial, sans-serif" font-size="30" font-weight="600" fill="#1e3a8a" stroke="white" stroke-width="8" paint-order="stroke" stroke-linejoin="round">{text}</text>')
        o.write('</svg>')
    print(out, W, H, len(paths), 'lines')

if __name__ == '__main__':
    top, bot = load(sys.argv[1]), load(sys.argv[2])
    for name, az, el in [('a', -60, 30), ('b', 120, 30), ('c', -150, 30), ('d', 30, 30)]:
        render([top, bot], az, el, f'view_{name}.svg', W=800)
