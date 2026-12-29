"""Make speech sound louder on the robot's small speaker (16 kHz mono floats in
the int16 range). The peak level limits the volume, the ear follows the mean:
  1. high-pass 200 Hz (a small speaker cannot play it, it only costs headroom)
  2. +4 dB around 2.8 kHz (consonants, where the ear is most sensitive)
  3. compressor 3:1 above -30 dBFS, attack 4 ms, release 90 ms
  4. gain to the wanted level, look-ahead limiter at -1 dBFS
"""
import math
from collections import deque

RATE = 16000


def _biquad(x, b, a):
    x1 = x2 = y1 = y2 = 0.0
    out = []
    for v in x:
        y = b[0] * v + b[1] * x1 + b[2] * x2 - a[0] * y1 - a[1] * y2
        x2, x1, y2, y1 = x1, v, y1, y
        out.append(y)
    return out


def _highpass(x, f, q=0.707):
    w = 2 * math.pi * f / RATE
    c, al = math.cos(w), math.sin(w) / (2 * q)
    n = 1 + al
    return _biquad(x, ((1 + c) / 2 / n, -(1 + c) / n, (1 + c) / 2 / n), (-2 * c / n, (1 - al) / n))


def _peak(x, f, db, q=0.9):
    w = 2 * math.pi * f / RATE
    g = 10 ** (db / 40)
    c, al = math.cos(w), math.sin(w) / (2 * q)
    n = 1 + al / g
    return _biquad(x, ((1 + al * g) / n, -2 * c / n, (1 - al * g) / n), (-2 * c / n, (1 - al / g) / n))


def voiced_rms_db(x, floor=-45.0):
    """Mean level of the 20 ms frames that carry sound, dBFS."""
    p = [sum(v * v for v in x[i:i + 320]) / 320 for i in range(0, max(1, len(x) - 319), 320)]
    p = [e for e in p if 10 * math.log10(e / 32768 ** 2 + 1e-12) > floor]
    return 10 * math.log10(sum(p) / len(p) / 32768 ** 2) if p else -120.0


def _limit(x, top, ahead=48):
    """Gain falls before each peak (3 ms look-ahead) and recovers in 50 ms."""
    need = [min(1.0, top / abs(v)) if v else 1.0 for v in x]
    q, low = deque(), [1.0] * len(x)  # minimum over the next `ahead` samples
    for i in range(len(x) + ahead):
        if i < len(x):
            while q and need[q[-1]] >= need[i]:
                q.pop()
            q.append(i)
        j = i - ahead
        if j >= 0:
            while q and q[0] < j:
                q.popleft()
            low[j] = need[q[0]] if q else 1.0
    g, rel, out = 1.0, 1 - math.exp(-1 / (0.05 * RATE)), []
    for i, v in enumerate(x):
        g = g + (low[i] - g) * (1 - math.exp(-6 / ahead) if low[i] < g else rel)
        out.append(max(-top, min(top, v * min(g, 1.0))))
    return out


def louder(x, target_db=-11.0):
    x = _peak(_highpass([float(v) for v in x], 200), 2800, 4.0)
    thr, env, g = 32768 ** 2 * 10 ** (-30 / 10), 0.0, 1.0
    win = 1 - math.exp(-1 / (0.008 * RATE))
    att, rel = 1 - math.exp(-1 / (0.004 * RATE)), 1 - math.exp(-1 / (0.09 * RATE))
    out = []
    for v in x:
        env += (v * v - env) * win
        want = (thr / env) ** (0.5 * (1 - 1 / 3)) if env > thr else 1.0
        g += (want - g) * (att if want < g else rel)
        out.append(v * g)
    top = 32768 * 10 ** (-1 / 20)
    y = out
    for _ in range(4):  # the limiter takes some level away again
        k = 10 ** ((target_db - voiced_rms_db(y)) / 20)
        out = [v * k for v in out]
        y = _limit(out, top)
    return y
