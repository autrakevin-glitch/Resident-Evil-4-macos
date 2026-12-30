"""Our own walk, written by hand as curves: eight directions and standing, a pistol held low in both hands.

Frame of every curve: x to the left, y up, z ahead of Leon, millimetres and degrees, the ground under him at 0. Angles: yaw is positive to
the left, pitch positive downwards ahead, roll positive to his right side. Nothing here comes from a game."""
import math
import numpy as np

CANALES = ['px', 'py', 'pz', 'pyaw', 'ppitch', 'proll', 'cyaw', 'cpitch', 'croll', 'hyaw', 'hpitch', 'hroll',
           'gx', 'gy', 'gz', 'gyaw', 'gpitch', 'groll'] + [s + c for s in 'rl' for c in ('x', 'y', 'z', 'yaw', 'pitch', 'toe', 'down')]
SOLE = 50.0          # from the joint of the toes to the ground
TOE = (91.0, 82.0)   # the joint of the toes from the ankle: below, ahead
ANKLE = SOLE + TOE[0]
N = 32               # samples in a cycle
# direction: turn of the hips, of the chest, lean of the chest ahead, cycle in mm
DIRS = {0: (-8, -27, 7.5, 1340), 45: (18, -18, 6.5, 1330), 90: (30, -12, 4.5, 1200), 135: (-20, -27, 3, 1180),
        180: (-12, -30, 2, 1150), 225: (10, -33, 3, 1180), 270: (-38, -38, 4.5, 1200), 315: (-30, -35, 6.5, 1330)}
DUTY = 0.60
s_ = lambda a: math.sin(math.radians(a))
c_ = lambda a: math.cos(math.radians(a))
def suave(x):
    x = min(1.0, max(0.0, x)); return x * x * x * (x * (6 * x - 15) + 10)
def herm(a, b, va, vb, t):
    return (2*t**3 - 3*t*t + 1) * a + (t**3 - 2*t*t + t) * va + (3*t*t - 2*t**3) * b + (t**3 - t*t) * vb

def pivote(pitch):
    """Where the ankle goes, up and ahead, when the foot tips by `pitch` over its toes (positive) or over its heel (negative)."""
    a, b = (TOE[1], -TOE[0]) if pitch > 0 else (-55.0, -ANKLE)
    c, s = c_(pitch), s_(pitch)
    # the pivot stays, the ankle turns around it: ankle = pivot - R(pitch) pivot
    z, y = a * c - b * s, b * c + a * -s
    return b - y, a - z

def pie(u, ciclo, c, lado):
    """One foot, `u` since it landed: along the way, height of the ankle, tip ahead along the foot, pitch, on the ground."""
    S = ciclo * DUTY
    frente = S * (0.5 - 0.055 * max(c, 0)); atras = frente - S
    choque = -20 * max(c, 0) + 16 * max(-c, 0) + 3 * (1 - abs(c))
    salida = 46 * max(c, 0) + 27 * (1 - abs(c)) + 14 * max(-c, 0)
    lift = 0.0
    if u < DUTY:
        s = frente - S * u / DUTY
        pitch = choque * (1 - suave(u / 0.13)) + salida * suave((u - 0.34) / (DUTY - 0.34)) ** 1.25
    else:
        t = (u - DUTY) / (1 - DUTY); v = -S / DUTY * (1 - DUTY)
        s = herm(atras, frente, v * 0.7, v * 0.45, t)
        pitch = salida + (choque - salida) * suave(t / 0.86)
        lift = (46 + 14 * max(c, 0)) * math.sin(math.pi * suave(t * 0.96 + 0.02)) ** 1.2
    dy, dz = pivote(pitch)
    return s, ANKLE + dy + lift, dz, pitch, 1.0 if 0.02 < u < DUTY - 0.06 else 0.0

def caminar(phi):
    cad, pecho, inclina, ciclo = DIRS[phi]
    d = np.array([s_(phi), c_(phi)]); perp = np.array([c_(phi), -s_(phi)])   # x, z: the way, and the left of it
    lat = abs(s_(phi)); ade = c_(phi)
    out = []
    for k in range(N):
        p = k / N; w = 2 * math.pi; r = {}
        apoyo = math.cos(w * (p - 0.31))                       # 1: over the right foot, -1: over the left one
        # the hips
        vaiven = -perp * 17 * apoyo * (1 if ade >= -0.1 else -1) if lat < 0.9 else np.array([-1, 0]) * 7 * apoyo
        r['px'], r['pz'] = vaiven[0], vaiven[1] + 14 * ade - 6 * lat
        r['py'] = -15 * math.cos(2 * w * (p - 0.045)) * (1 - 0.35 * lat) - 14 * lat - 8 * max(-ade, 0)
        r['pyaw'] = cad + 6.5 * math.cos(w * (p - 0.02)) * ade + 5 * lat * math.cos(w * (p - 0.05)) * (1 if s_(phi) > 0 else -1)
        r['ppitch'] = 5 * max(ade, 0) + 3 * lat + 1.2 * math.cos(2 * w * (p - 0.1))
        r['proll'] = -3.6 * apoyo
        # the chest: turns against the hips, a little later, and much less than they do
        r['cyaw'] = pecho - 3.2 * math.cos(w * (p - 0.07)) * ade
        r['cpitch'] = inclina + 1.1 * math.cos(2 * w * (p - 0.13))
        r['croll'] = 1.5 * math.cos(w * (p - 0.36)) - 2.2 * s_(phi)
        r['hyaw'] = 7 * s_(phi) * (1 if ade > -0.5 else 0.3); r['hpitch'] = 4 + 0.5 * math.cos(2 * w * (p - 0.2)); r['hroll'] = 0.5 * apoyo
        # the hands, from the chest; the barrel, from where he faces. They follow the steps with some delay
        r['gx'] = -80 + 5 * math.cos(w * (p - 0.42)); r['gy'] = -62 + 7 * math.cos(2 * w * (p - 0.24)); r['gz'] = 345 + 4 * math.cos(2 * w * (p - 0.3))
        r['gyaw'] = 6 + 1.6 * math.cos(w * (p - 0.45)); r['gpitch'] = 27 + 1.8 * math.cos(2 * w * (p - 0.3)); r['groll'] = 4 + 1.2 * math.cos(w * (p - 0.4))
        for lado, n, u in ((-1, 'r', p % 1), (1, 'l', (p + 0.5) % 1)):
            base = lado * np.array([c_(cad), -s_(cad)]) * 78
            a, b = float(base @ d), float(base @ perp)
            quiere = (52 + 26 * lat)                            # the feet pass each other by that much
            b = math.copysign(max(abs(b) if lat > 0.3 else 0, quiere), b if abs(b) > 1 else lado)
            yaw = cad * 0.95 + lado * 7 + (8 if phi == 90 else -8 if phi == 270 else 0)
            c = c_(yaw - phi)
            s, y, dz, pitch, suelo = pie(u, ciclo, c, lado)
            q = d * (s + a * 0.75) + perp * b + np.array([s_(yaw), c_(yaw)]) * dz
            r[n + 'x'], r[n + 'y'], r[n + 'z'], r[n + 'yaw'], r[n + 'pitch'] = q[0], y, q[1], yaw, pitch
            r[n + 'toe'] = pitch if pitch > 0 and suelo_o_salida(u) else pitch * 0.25 if pitch > 0 else 0
            r[n + 'down'] = suelo
        out.append([r[c] for c in CANALES])
    return ciclo, out

def suelo_o_salida(u):
    return u < DUTY + 0.03

def quieto(n=N):
    out = []
    for k in range(n):
        w = 2 * math.pi * k / n; a = math.sin(w); b = math.sin(w - 0.9)
        r = dict(px=-10 + 5 * math.sin(w - 0.4), py=12 - 3 * b, pz=0, pyaw=-20 + 0.8 * a, ppitch=4, proll=0.8 * a, cyaw=-30 + 0.6 * b, cpitch=6 - 1.3 * a,
                 croll=0.4 * b, hyaw=0.8 * b, hpitch=3 + 0.5 * a, hroll=0, gx=-80, gy=-76 + 5 * b, gz=340, gyaw=6 + 0.7 * a, gpitch=31 + 1.2 * b, groll=4,
                 rx=-116, ry=ANKLE, rz=-92, ryaw=-34, rpitch=0, rtoe=0, rdown=1, lx=98, ly=ANKLE, lz=98, lyaw=2, lpitch=0, ltoe=0, ldown=1)
        out.append([r[c] for c in CANALES])
    return 0, out

CLIPS = {'idle': quieto(), **{f'walk_{a:03d}': caminar(a) for a in DIRS}}
