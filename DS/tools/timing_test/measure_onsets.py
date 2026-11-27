import sys, wave
import numpy as np
w = wave.open(sys.argv[1], 'rb'); sr = 33513982 / 1024
x = np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').reshape(-1, 2)[:, 0].astype(np.float64)
ref = [(l.split()[0], float(l.split()[1])) for l in open(sys.argv[2])]
# envelope: RMS over 1 ms, hop 1 sample via cumulative sum
W = 33
c = np.concatenate([[0], np.cumsum(x * x)])
X = np.fft.fft(x); h = np.zeros(len(x)); h[0] = 1; h[1:len(x)//2] = 2; h[len(x)//2] = 1
env = np.abs(np.fft.ifft(X * h)); env = np.convolve(env, np.ones(W)/W, 'same')[: len(x) - W + 1]
def onset(t_exp, shift):
    a = int((t_exp + shift - 0.04) * sr); b = int((t_exp + shift + 0.07) * sr)
    if a < 0 or b >= len(env): return None
    seg = env[a:b]
    base = seg[:int(0.01 * sr)].min(); pk = seg.max()
    if pk - base < 30: return None
    i = np.argmax(seg >= base + 0.5 * (pk - base))
    return (a + i + W / 2) / sr - t_exp - shift
# find global shift (capture may start a few hops late) using the first piano note
first = ref[0][1]
best = None
for sh in np.arange(-0.3, 0.3, 0.001):
    a = int((first + sh) * sr)
    if a < 0: continue
    v = env[a:a + int(0.02 * sr)].mean()
    pass
# simpler: first time env exceeds threshold
th = 0.2 * env[: int(5 * sr)].max()
t0 = np.argmax(env > th) / sr
shift = t0 - first
for kind in ('P', 'D'):
    errs = [onset(t, shift) for k, t in ref if k == kind]
    errs = np.array([e for e in errs if e is not None]) * 1000
    if len(errs) == 0: continue
    print(kind, 'median raw offset ms', round(float(np.median(errs)),2))
    errs -= np.median(errs)
    print(f"{kind}: n={len(errs)}  onset error (ms, median removed): std {errs.std():5.2f}  min {errs.min():6.2f}  max {errs.max():6.2f}  p-p {errs.max()-errs.min():5.2f}")

sr_true = sr
errs = []
for k, t in ref:
    if k != 'P': continue
    e = onset(t, shift)
    off = int(round(t * sr_true)) % 1024
    errs.append((off, None if e is None else e * 1000))
med = np.median([e for o, e in errs if e is not None])
for o, e in sorted(errs):
    print(f"off {o:4d}  err {e - med:7.2f}" if e is not None else f"off {o:4d} none")


