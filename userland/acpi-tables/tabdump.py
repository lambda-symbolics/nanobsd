import os, struct, sys
fd = os.open("/dev/mem", os.O_RDONLY)
xsdt = 0x94ffc188
hdr = os.pread(fd, 36, xsdt); ln = struct.unpack_from("<I", hdr, 4)[0]
body = os.pread(fd, ln, xsdt)
n = (ln - 36) // 8
seen = {}
for i in range(n):
    pa = struct.unpack_from("<Q", body, 36 + 8 * i)[0]
    h = os.pread(fd, 36, pa); sig = h[:4].decode(errors="replace"); tl = struct.unpack_from("<I", h, 4)[0]
    oem = h[16:24].decode(errors="replace").strip()
    data = os.pread(fd, tl, pa)
    name = "%s-%02d.aml" % (sig, i)
    open(name, "wb").write(data)
    print(name, tl, oem)
