import os, pty, select, sys, time
cmd = sys.argv[1:]
pid, fd = pty.fork()
if pid == 0:
    os.execvp(cmd[0], cmd)
out = bytearray()
def pump(t):
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try:
                data = os.read(fd, 65536)
            except OSError:
                return
            if not data:
                return
            out.extend(data)
t0 = time.time()
pump(1.5)                      # startup: saved networks drawn, scan running
for k in [b"j", b"k", b"j"]:   # navigate during the scan
    os.write(fd, k); pump(0.2)
os.write(fd, b"a"); pump(0.2)  # manual entry, still during the scan
for c in b"Hidden":
    os.write(fd, bytes([c])); pump(0.05)
os.write(fd, b"\r"); pump(0.2)
for c in b"password1":
    os.write(fd, bytes([c])); pump(0.05)
os.write(fd, b"\r"); pump(0.3)
os.write(fd, b"\x1b[A"); pump(0.3)   # an arrow key, sent as one write
pump(5.0)                      # scan and connect finish
os.write(fd, b"q"); pump(2.0)
try:
    wpid, status = os.waitpid(pid, 0)
except ChildProcessError:
    status = -1
sys.stdout.buffer.write(out)
sys.stderr.write("\nEXIT %s after %.1fs, %d bytes of output\n" % (status, time.time() - t0, len(out)))
