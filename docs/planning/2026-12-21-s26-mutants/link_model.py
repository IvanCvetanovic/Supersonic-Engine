#!/usr/bin/env python3
"""A second implementation of S26's LinkSimulator pipeline and of test_netlink's pinned-stream harness, written from the card's text and not from the C++ (it shares no code with it).
Prints the pinned hash of each preset's delivered stream. Used to confirm the literals in tests/test_netlink.cpp."""
M = (1 << 64) - 1
PPM = 1000000

PRESETS = {
    "perfect": {},
    "lan": dict(lat=1000, jit=500),
    "broadband": dict(lat=15000, jit=5000, loss=5000, dup=1000),
    "wifi": dict(lat=20000, jit=20000, loss=10000, enter=5000, exit=300000, dup=2000, reo=10000, reod=30000),
    "mobile": dict(lat=60000, jit=30000, loss=20000, enter=10000, exit=200000, dup=5000, reo=20000, reod=50000, bps=64000, mq=300000),
    "congested": dict(lat=100000, jit=50000, loss=50000, enter=20000, exit=100000, dup=10000, reo=30000, reod=80000, bps=16000, mq=250000),
    "hostile": dict(lat=150000, jit=100000, loss=100000, enter=40000, exit=80000, dup=20000, reo=50000, reod=120000, bps=8000, mq=400000, mtu=576),
}


class SplitMix:
    def __init__(self, seed):
        self.s = seed & M

    def next(self):
        self.s = (self.s + 0x9E3779B97F4A7C15) & M
        z = self.s
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & M
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & M
        return z ^ (z >> 31)


class Link:
    def __init__(self, p, seed):
        self.p = p
        self.r = SplitMix(seed)
        self.bad = False
        self.busy = 0
        self.n = 0
        self.held = []   # (release, n, id, size)
        self.c = dict(offered=0, bytesOffered=0, mtu=0, burst=0, loss=0, bw=0, dup=0, reo=0, entered=0, released=0, bytesReleased=0)

    def send(self, now, ident, size):
        p, c = self.p, self.c
        c["offered"] += 1
        c["bytesOffered"] += size
        d = [self.r.next() for _ in range(7)]
        chain, burstloss, loss, jit, reo, dup, cjit = d
        if not self.bad:
            if chain % PPM < p.get("enter", 0):
                self.bad = True
                c["entered"] += 1
        elif chain % PPM < p.get("exit", 0):
            self.bad = False
        if p.get("mtu", 0) and size > p["mtu"]:
            c["mtu"] += 1
            return
        if self.bad and burstloss % PPM < p.get("bl", PPM):
            c["burst"] += 1
            return
        if loss % PPM < p.get("loss", 0):
            c["loss"] += 1
            return
        leaves = now
        if p.get("bps", 0):
            start = max(now, self.busy)
            if p.get("mq", 0) and start - now > p["mq"]:
                c["bw"] += 1
                return
            occ = (size * 1000000 + p["bps"] - 1) // p["bps"]
            self.busy = start + occ
            leaves = self.busy
        lat, jt = p.get("lat", 0), p.get("jit", 0)
        delay = lat + jit % (jt + 1)
        if reo % PPM < p.get("reo", 0):
            delay += p.get("reod", 0)
            c["reo"] += 1
        self.held.append((leaves + delay, self.n, ident, size)); self.n += 1
        if dup % PPM < p.get("dup", 0):
            c["dup"] += 1
            self.held.append((leaves + lat + cjit % (jt + 1), self.n, ident, size)); self.n += 1

    def pump(self, now):
        out = []
        self.held.sort()
        while self.held and self.held[0][0] <= now:
            rel, n, ident, size = self.held.pop(0)
            self.c["released"] += 1
            self.c["bytesReleased"] += size
            out.append((ident, size))
        return out


class Fnv:
    def __init__(self):
        self.h = 0xCBF29CE484222325

    def b(self, x):
        self.h ^= x
        self.h = (self.h * 0x100000001B3) & M

    def u32(self, v):
        for i in range(4):
            self.b((v >> (8 * i)) & 0xFF)

    def u64(self, v):
        for i in range(8):
            self.b((v >> (8 * i)) & 0xFF)


def pinned_size(i):
    return 40 + (((i * 0x9E3779B97F4A7C15) & M) >> 33) % 400


def run(preset, seed, count=2000, spacing=5000, step=1000, tail=5000000):
    link = Link(PRESETS[preset], seed)
    got = []
    nxt = 0
    end = count * spacing + tail
    t = 0
    while t <= end:
        while nxt < count and nxt * spacing <= t:
            link.send(t, nxt, pinned_size(nxt))
            nxt += 1
        # the C++ pumps inside Send for a datagram that is due at once: a release time <= now is released by the Send itself,
        # and the receiver takes everything at the end of the step, so a pump at the end of the step is the same stream.
        for ident, size in link.pump(t):
            got.append((ident, t, size))
        t += step
    f = Fnv()
    f.u64(len(got))
    for ident, at, size in got:
        f.u32(ident); f.u64(at); f.u32(size)
    c = link.c
    for v in (c["offered"], c["bytesOffered"], c["mtu"], c["burst"], c["loss"], c["bw"], c["dup"], c["reo"], c["entered"], c["released"], c["bytesReleased"]):
        f.u64(v)
    return f.h


if __name__ == "__main__":
    seed = 0x5EED5EED26C0FFEE
    for name in ("perfect", "lan", "broadband", "wifi", "mobile", "congested", "hostile"):
        print("%-10s %016x" % (name, run(name, seed)))
