# Real /usr/local/bin/wifi in a pty: navigation keys only (j j k) while the
# live scan runs, then q.  Times how long each key takes to show up as a
# selection redraw (reverse video), against when the scan result appears.
import fcntl, os, pty, select, struct, sys, termios, time
pid, fd = pty.fork()
if pid == 0:
    os.environ["TERM"] = "xterm"
    os.execv("/usr/local/bin/wifi", ["wifi"])
fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", 40, 120, 0, 0))
t0 = time.time()
chunks = []
def pump(t):
    end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.02)
        if r:
            try:
                d = os.read(fd, 65536)
            except OSError:
                return
            if not d:
                return
            chunks.append((time.time() - t0, d))
events = []
pump(1.5)
for k in [b"j", b"j", b"k"]:
    events.append((time.time() - t0, k))
    os.write(fd, k)
    pump(0.5)
pump(25)
events.append((time.time() - t0, b"q"))
os.write(fd, b"q")
pump(3)
try:
    _, status = os.waitpid(pid, 0)
except ChildProcessError:
    status = None
done = next((t for t, d in chunks if b"networks in range" in d or b"scan saw nothing" in d), None)
ticks = sorted(set(int(x) for t, d in chunks for x in __import__("re").findall(rb"scanning (\d+)s", d)))
print("scan result shown at %s s; activity line showed scanning %s s" % (("%.1f" % done) if done else "never", ticks))
for t, k in events[:-1]:
    resp = next((ct for ct, d in chunks if ct > t and b";7" in d), None)
    print("key %s sent at %.2f s: selection redrawn %s; scan %s" % (k.decode(), t,
          ("%.3f s later" % (resp - t)) if resp else "never",
          "still running" if (done is None or resp is not None and resp < done) else "finished"))
print("exit status %s after %.1f s" % (status, time.time() - t0))
