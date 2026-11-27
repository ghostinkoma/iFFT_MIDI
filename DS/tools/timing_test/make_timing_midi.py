# timing test 2: 16 piano notes every 0.25 s with in-hop offsets swept, then hi-hat every 150 ms
import sys
TPB = 960; TEMPO = 500000
def ticks(sec): return round(sec * 1e6 / (TEMPO / TPB))
ev = []; times = []
for i in range(16):
    t = 0.3 + 0.25 * i + ((i * 61) % 1024) / 32728.5
    n = 60 if i % 2 == 0 else 84
    ev.append((ticks(t), bytes([0x90, n, 100]))); ev.append((ticks(t + 0.06), bytes([0x80, n, 0])))
    times.append(('P', t))
t = 4.8
while t < 8.8:
    ev.append((ticks(t), bytes([0x99, 42, 110]))); ev.append((ticks(t + 0.05), bytes([0x89, 42, 0])))
    times.append(('D', t)); t += 0.15
ev.sort(key=lambda e: e[0])
def vl(v):
    b = [v & 0x7F]; v >>= 7
    while v: b.insert(0, (v & 0x7F) | 0x80); v >>= 7
    return bytes(b)
trk = bytearray(b'\x00\xFF\x51\x03' + TEMPO.to_bytes(3, 'big') + b'\x00\xC0\x00')
last = 0
for tk, m in ev:
    trk += vl(tk - last) + m; last = tk
trk += b'\x00\xFF\x2F\x00'
data = b'MThd' + (6).to_bytes(4, 'big') + (0).to_bytes(2, 'big') + (1).to_bytes(2, 'big') + TPB.to_bytes(2, 'big')
data += b'MTrk' + len(trk).to_bytes(4, 'big') + trk
open(sys.argv[1], 'wb').write(data)
with open(sys.argv[2], 'w') as f:
    for k, t in times: f.write(f"{k} {ticks(t) * (TEMPO / TPB) / 1e6:.6f}\n")
print(len(times), "notes")
