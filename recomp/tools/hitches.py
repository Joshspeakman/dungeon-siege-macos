#!/usr/bin/env python3
"""hitches.py <DS_HITCHLOG file> [--after <s>] [--frames <n>] [--depth <n>]: what the game's main thread did in its long
frames. For each of the longest: its length and counts, then the functions with the most time (including what they call)."""
import argparse, collections
p = argparse.ArgumentParser(); p.add_argument("log"); p.add_argument("--after", type=float, default=0); p.add_argument("--frames", type=int, default=6); p.add_argument("--top", type=int, default=28)
a = p.parse_args(); frames = []
for l in open(a.log, errors="replace"):
    if l.startswith("FRAME"): frames.append((float(l.split(" at ")[1].split(" s")[0]), float(l.split(": ")[1].split(" ms")[0]), l.strip(), []))
    elif frames and not l.startswith("OK"): frames[-1][3].append(l.rsplit(" ", 1)[0].split(";"))
frames = [f for f in frames if f[0] >= a.after]
print(f"{len(frames)} long frames, {sum(f[1] for f in frames):.0f} ms in all")
for t, ms, head, st in sorted(frames, key=lambda f: -f[1])[:a.frames]:
    print("\n" + head); inc = collections.Counter(); leaf = collections.Counter()
    for s in st: inc.update(set(s)); leaf[s[-1]] += 1
    k = ms / max(1, len(st))
    print("  leaf: " + ", ".join(f"{n} {c*k:.0f}" for n, c in leaf.most_common(9)))
    print("  with callees (ms): " + ", ".join(f"{n} {c*k:.0f}" for n, c in inc.most_common(a.top) if c < len(st) * .97))
