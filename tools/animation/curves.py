"""Our own standing, walking and running, written by hand as curves; the pistol is carried in the right hand, the left arm swings free.

Frame of every curve: x to the left, y up, z ahead of the body, millimetres and degrees, the ground under him at 0. Angles: yaw is positive
to the left, pitch positive downwards ahead, roll positive to his right side. The hands are placed from the chest, turned with it. The body is
turned towards the way he goes by the game's side (remaster.cpp): the eight directions here are what is left between the two.
Nothing here comes from a game; what comes from a free library is said below."""
import json
import math
import os
import numpy as np

CANALES = ['px', 'py', 'pz', 'pyaw', 'ppitch', 'proll', 'cyaw', 'cpitch', 'croll', 'hyaw', 'hpitch', 'hroll',
           'rhx', 'rhy', 'rhz', 'rwrist', 'lhx', 'lhy', 'lhz', 'lwrist'] + [s + c for s in 'rl' for c in ('x', 'y', 'z', 'yaw', 'pitch', 'toe', 'down')]
SOLE = 50.0          # from the joint of the toes to the ground
TOE = (91.0, 82.0)   # the joint of the toes from the ankle: below, ahead
ANKLE = SOLE + TOE[0]
SHOULDER = (172.0, 148.0, -21.0)   # from the joint of the chest
N = 32               # samples in a cycle
# direction: turn of the hips and of the chest, lean of the chest ahead, cycle in mm
WALK = {0: (0, -2, 6, 1600), 45: (18, 10, 5.5, 1560), 90: (30, 18, 4.5, 1350), 135: (-20, -12, 2.5, 1370),
        180: (0, -3, 1, 1370), 225: (20, 10, 2.5, 1370), 270: (-30, -20, 4.5, 1350), 315: (-18, -13, 5.5, 1560)}
RUN = {0: (0, 0, 15, 2980), 45: (22, 14, 14, 2800), 90: (42, 28, 12, 2600), 135: (-20, -12, 6, 2300),
       180: (0, 0, 4, 2200), 225: (20, 12, 6, 2300), 270: (-42, -28, 12, 2600), 315: (-22, -14, 14, 2800)}
s_ = lambda a: math.sin(math.radians(a))
c_ = lambda a: math.cos(math.radians(a))
def suave(x):
    x = min(1.0, max(0.0, x)); return x * x * x * (x * (6 * x - 15) + 10)
def herm(a, b, va, vb, t):
    return (2*t**3 - 3*t*t + 1) * a + (t**3 - 2*t*t + t) * va + (3*t*t - 2*t**3) * b + (t**3 - t*t) * vb
def por_puntos(t, pts):
    """A smooth curve through (t, value) points, flat at none of them (Catmull-Rom)."""
    for i in range(len(pts) - 1):
        if t <= pts[i + 1][0]: break
    (t0, a), (t1, b) = pts[i], pts[i + 1]; h = t1 - t0
    ma = (b - pts[i - 1][1]) / (t1 - pts[i - 1][0]) if i > 0 else (b - a) / h
    mb = (pts[i + 2][1] - a) / (pts[i + 2][0] - t0) if i + 2 < len(pts) else (b - a) / h
    return herm(a, b, ma * h, mb * h, (t - t0) / h)

def pivote(pitch):
    """Where the ankle goes, up and ahead, when the foot tips by `pitch` over its toes (positive) or over its heel (negative)."""
    a, b = (TOE[1], -TOE[0]) if pitch > 0 else (-55.0, -ANKLE)
    c, s = c_(pitch), s_(pitch)
    z, y = a * c - b * s, b * c - a * s
    return b - y, a - z

def pie_andando(u, ciclo, c):
    """One foot, `u` since it landed: along the way, height of the ankle, ahead along the foot, pitch, toes, on the ground."""
    D = 0.58 - 0.03 * c; S = ciclo * D
    frente = S * (0.5 - 0.055 * max(c, 0)); atras = frente - S
    choque = -21 * max(c, 0) + 17 * max(-c, 0) + 3 * (1 - abs(c))
    salida = 48 * max(c, 0) + 27 * (1 - abs(c)) + 15 * max(-c, 0)
    lift = 0.0
    if u < D:
        s = frente - S * u / D
        pitch = choque * (1 - suave(u / 0.13)) + salida * suave((u - 0.34) / (D - 0.34)) ** 1.25
    else:
        t = (u - D) / (1 - D); v = -S / D * (1 - D)
        s = herm(atras, frente, v * 0.7, v * 0.45, t)
        pitch = salida + (choque - salida) * suave(t / 0.86)
        lift = (48 + 16 * max(c, 0) + 14 * max(-c, 0)) * math.sin(math.pi * suave(t * 0.96 + 0.02)) ** 1.2
    dy, dz = pivote(pitch)
    toe = 0 if pitch <= 0 else pitch if u < D + 0.03 else pitch * 0.25
    return s, ANKLE + dy + lift, dz, pitch, toe, 1.0 if 0.02 < u < D - 0.06 else 0.0

def pie_corriendo(u, ciclo, c):
    D = 0.31; S = ciclo * D; ade = max(c, 0)
    frente = S * (0.5 - 0.13 * ade); atras = frente - S
    choque = -7 * ade + 12 * max(-c, 0) + 4 * (1 - abs(c)); salida = 58 * ade + 34 * (1 - abs(c)) + 24 * max(-c, 0)
    lift = 0.0
    if u < D:
        s = frente - S * u / D
        pitch = choque * (1 - suave(u / 0.07)) + salida * suave((u - 0.12) / (D - 0.12)) ** 1.2
        lift = 0.0
    else:
        t = (u - D) / (1 - D); v = -S / D * (1 - D)
        s = herm(atras, frente, v * 0.42, v * 0.30, t)
        k = 0.45 + 0.55 * ade
        pitch = por_puntos(t, [(0, salida), (0.24, salida + 30 * k), (0.5, 48 * k), (0.78, -4), (1, choque)])
        lift = por_puntos(t, [(0, 0), (0.14, 95 * k), (0.34, 235 * k), (0.56, 175 * k), (0.8, 70 * k), (1, 0)])
    dy, dz = pivote(pitch)
    toe = 0 if pitch <= 0 else pitch if u < D + 0.02 else pitch * 0.2
    return s, ANKLE + dy + lift, dz, pitch, toe, 1.0 if 0.02 < u < D - 0.05 else 0.0

def brazo(lado, ang, largo, abre):
    """The hand from the chest: the arm hangs, swung ahead by `ang` degrees, `largo` from the shoulder, `abre` away from the body."""
    x, y, z = SHOULDER
    return lado * (x + abre), y - largo * c_(ang), z + largo * s_(ang)

def ciclo_de(phi, corre):
    cad, pecho, inclina, ciclo = (RUN if corre else WALK)[phi]
    d = np.array([s_(phi), c_(phi)]); perp = np.array([c_(phi), -s_(phi)])   # x, z: the way, and the left of it
    lat = abs(s_(phi)); ade = c_(phi); w = 2 * math.pi; out = []
    for k in range(N):
        p = k / N; r = {}; C = lambda a, n=1: math.cos(w * n * (p - a))
        if corre:
            apoyo = C(0.15)                                    # 1: over the right foot, -1: over the left one
            r['px'], r['pz'] = -perp * 9 * apoyo + d * 0; r['pz'] += 26 * ade
            r['py'] = -34 - 30 * C(0.135, 2)
            r['pyaw'] = cad + 9 * C(0.98) * ade; r['ppitch'] = 9 * max(ade, 0) + 3 * lat + 2 * C(0.3, 2); r['proll'] = -4.5 * apoyo
            r['cyaw'] = pecho - 11 * C(0.0) * ade; r['cpitch'] = inclina + 2.2 * C(0.2, 2); r['croll'] = 2.6 * C(0.2) - 3 * s_(phi)
            r['hyaw'] = pecho * 0.8 - 2 * C(0.0); r['hpitch'] = 7 + 1.5 * C(0.25, 2); r['hroll'] = 0.8 * apoyo
            a = -C(0.02) * 0.5 + 0.5                            # right hand: 1 ahead when the left foot lands
            b = 1 - a
            r['rhx'] = -232 + 74 * suave(a); r['rhy'] = -150 + 92 * a * a - 10 * C(0.2, 2); r['rhz'] = -18 + 205 * a; r['rwrist'] = 14 - 8 * a
            r['lhx'] = 246 - 118 * suave(b); r['lhy'] = -168 + 170 * b * b - 10 * C(0.2, 2); r['lhz'] = -92 + 340 * b; r['lwrist'] = -6
        else:
            apoyo = C(0.31)
            vaiven = -perp * 20 * apoyo if lat < 0.9 else np.array([-1, 0]) * 7 * apoyo
            r['px'], r['pz'] = vaiven[0], vaiven[1] + 14 * ade - 6 * lat
            r['py'] = -14 * max(ade, 0) - 17 * C(0.045, 2) * (1 - 0.35 * lat) - 12 * lat - 8 * max(-ade, 0)
            r['pyaw'] = cad + 8 * C(0.02) * ade + 5 * lat * C(0.05) * (1 if s_(phi) > 0 else -1)
            r['ppitch'] = 4 * max(ade, 0) + 3 * lat + 1.4 * C(0.1, 2); r['proll'] = -4.2 * apoyo
            # the chest turns against the hips, a little later: this is what makes the back alive
            r['cyaw'] = pecho - 7.5 * C(0.06) * ade - 2.5 * lat * C(0.1)
            r['cpitch'] = inclina + 1.5 * C(0.13, 2); r['croll'] = 2.6 * C(0.35) - 2 * s_(phi)
            r['hyaw'] = pecho * 0.6 - 1.5 * C(0.08); r['hpitch'] = 4 + 0.8 * C(0.2, 2); r['hroll'] = 0.7 * apoyo
            fuerza = 1 if ade > 0.5 else 0.6
            ar = 13 - 9 * C(0.04) * fuerza; al = 7 + 21 * C(0.04) * fuerza
            r['rhx'], r['rhy'], r['rhz'] = brazo(-1, ar, 478 - 6 * C(0.5), 52); r['rwrist'] = 10 + 2 * C(0.3, 2)
            r['lhx'], r['lhy'], r['lhz'] = brazo(1, al, 500 - 16 * C(0.06) * fuerza, 44); r['lwrist'] = -8 - 6 * C(0.12)
        for lado, n, u in ((-1, 'r', p % 1), (1, 'l', (p + 0.5) % 1)):
            base = lado * np.array([c_(cad), -s_(cad)]) * (60 if corre else 78)
            a, b = float(base @ d), float(base @ perp)
            quiere = (34 if corre else 50) + 26 * lat           # the feet pass each other by that much
            b = math.copysign(max(abs(b) if lat > 0.3 else 0, quiere), b if abs(b) > 1 else lado)
            yaw = cad * 0.95 + lado * (4 if corre else 7) + (8 if phi == 90 else -8 if phi == 270 else 0)
            s, y, dz, pitch, toe, suelo = (pie_corriendo if corre else pie_andando)(u, ciclo, c_(yaw - phi))
            q = d * (s + a * 0.75) + perp * b + np.array([s_(yaw), c_(yaw)]) * dz
            for c, v in zip(('x', 'y', 'z', 'yaw', 'pitch', 'toe', 'down'), (q[0], y, q[1], yaw, pitch, toe, suelo)): r[n + c] = v
        out.append([float(r[c]) for c in CANALES])
    return ciclo, out

def quieto():
    out = []
    for k in range(N):
        w = 2 * math.pi * k / N; a = math.sin(w); b = math.sin(w - 0.9)
        rh = brazo(-1, 13 + 0.8 * b, 482 - 4 * a, 50); lh = brazo(1, 8 + 0.8 * b, 500 - 5 * a, 46)
        r = dict(px=-16 + 5 * math.sin(w - 0.4), py=34 - 3 * b, pz=0, pyaw=-12 + 0.8 * a, ppitch=2, proll=-1.5 + 0.8 * a, cyaw=-9 + 0.8 * b, cpitch=4 - 1.4 * a,
                 croll=1 + 0.5 * b, hyaw=-1 + 0.8 * b, hpitch=3 + 0.6 * a, hroll=0, rhx=rh[0], rhy=rh[1], rhz=rh[2], rwrist=10, lhx=lh[0], lhy=lh[1], lhz=lh[2], lwrist=-10,
                 rx=-108, ry=ANKLE, rz=-62, ryaw=-28, rpitch=0, rtoe=0, rdown=1, lx=92, ly=ANKLE, lz=76, lyaw=4, lpitch=0, ltoe=0, ldown=1)
        out.append([float(r[c]) for c in CANALES])
    return 0, out

DIRS = sorted(WALK)
PROPIOS = {'idle': quieto(), **{f'walk_{a:03d}': ciclo_de(a, False) for a in DIRS}, **{f'run_{a:03d}': ciclo_de(a, True) for a in DIRS}}

# Straight ahead, some of the walk and most of the sprint of the Universal Animation Library by Quaternius (CC0), brought to Leon's bones and to
# the length of his steps: library.json. The right arm, with the pistol, is always ours.
PARTE = {'walk': 0.25, 'run': 0.65}
CLIPS = dict(PROPIOS)
_f = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'library.json')
if os.path.exists(_f):
    LIB = json.load(open(_f)); assert LIB['channels'] == CANALES
    for n, k in PARTE.items():
        ciclo, mia = PROPIOS[n + '_000']; out = []
        V = [dict(zip(CANALES, r)) for r in LIB[n]]
        medio = {c: sum(v[c] for v in V) / N for c in CANALES}
        for q, a in enumerate(mia):
            r = dict(zip(CANALES, a)); v = V[q]
            for c in CANALES:
                if c.startswith('rh') or c == 'rwrist' or c.endswith(('down', 'yaw')) and c[0] in 'rl': continue
                w = k
                if c[0] in 'rl' and c[1] in 'xyzpt':       # a foot on the ground is ours, so that it holds; in the air it is mostly theirs
                    cerca = min(min((q - i) % N, (i - q) % N) for i in range(N) if mia[i][CANALES.index(c[0] + 'down')] > 0.5)
                    w = k * suave((cerca - 1) / 5)
                b = v[c]
                if c in ('croll', 'proll'): b *= 0.4       # seen from behind they rock too much
                elif c == 'cyaw': b *= 0.5
                elif c == 'py': b = (b - medio[c]) * 0.7 + (-46 if n == 'run' else -20)
                r[c] = r[c] + (b - r[c]) * w
            out.append([r[c] for c in CANALES])
        CLIPS[n + '_000'] = (ciclo, out)

def girado(r, beta, pecho=0.9, cabeza=0.45):
    """The same pose with the body turned by beta: for the pictures, as remaster.cpp does it."""
    v = dict(zip(CANALES, r)); c, s = c_(beta), s_(beta)
    for x, z in (('px', 'pz'), ('rx', 'rz'), ('lx', 'lz')): v[x], v[z] = v[x] * c + v[z] * s, v[z] * c - v[x] * s
    for a in ('pyaw', 'ryaw', 'lyaw'): v[a] += beta
    v['cyaw'] += beta * pecho; v['hyaw'] += beta * cabeza
    return [v[c] for c in CANALES]
