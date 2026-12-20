import re, sys

# The STATIC/DYNAMIC combo declarations at the top of a .fxc, for one target (ps20b, vs30, ...).
# Index layout matches Valve's generated .inc headers: dynamic combos first, then static ones,
# each scaled by the product of the ranges before it.

TARGET_TAGS = {"ps20", "ps20b", "ps30", "vs20", "vs30", "vs11", "ps11", "ps14"}
PLATFORM_TAGS = {"PC", "XBOX", "SRGB", "LINUX", "OSX", "!SRGB"}

class Combo:
    def __init__(self, name, lo, hi, init):
        self.name, self.lo, self.hi, self.init = name, lo, hi, init

    def count(self):
        return self.hi - self.lo + 1

def parse(path, target, platform="PC"):
    statics, dynamics, skips = [], [], []
    for line in open(path, encoding="latin-1"):
        m = re.match(r'\s*//\s*(STATIC|DYNAMIC)\s*:\s*"(\w+)"\s*"(-?\d+)\.\.(-?\d+)"(.*)', line)
        s = re.match(r'\s*//\s*SKIP\s*:(.*)', line)
        if not m and not s:
            continue
        rest = m.group(5) if m else s.group(1)
        tags = re.findall(r"\[([^\]=][^\]]*)\]", rest)
        init = re.search(r"\[=\s*([^\]]+)\]", rest)
        targets = [t.strip() for t in tags if t.strip() in TARGET_TAGS]
        platforms = [t.strip() for t in tags if t.strip() in PLATFORM_TAGS]
        if targets and target not in targets:
            continue
        if platforms and platform not in platforms:
            continue
        if s:
            skips.append(re.sub(r"\[[^\]]*\]", "", rest).strip())
            continue
        c = Combo(m.group(2), int(m.group(3)), int(m.group(4)), init.group(1).strip() if init else None)
        (statics if m.group(1) == "STATIC" else dynamics).append(c)
    return statics, dynamics, skips

def scales(statics, dynamics):
    out, scale = {}, 1
    for c in dynamics:
        out[c.name] = scale
        scale *= c.count()
    ndyn = scale
    for c in statics:
        out[c.name] = scale
        scale *= c.count()
    return out, ndyn, scale

if __name__ == "__main__":
    st, dy, sk = parse(sys.argv[1], sys.argv[2])
    sc, ndyn, total = scales(st, dy)
    print("dynamic combos", ndyn, "total", total)
    for c in dy:
        print("  dynamic", c.name, c.lo, c.hi, "scale", sc[c.name], c.init or "")
    for c in st:
        print("  static ", c.name, c.lo, c.hi, "scale", sc[c.name], c.init or "")
