#!/usr/bin/env python3
"""A stand-in for the Carbonian Screen app (tests/cases.sh, case_screend): listens on 7711 (control) and 7710 (picture) of 127.0.0.1,
answers hello, takes size/touch, sends a touch sequence after `touch on`, and counts the picture messages and key frames.
Writes its findings to the file given as argument when it is told TERM."""
import signal, socket, struct, sys, threading, time

out = sys.argv[1]
state = {"codec": "", "msgs": 0, "idr": 0, "bytes": 0, "size": "", "touch": False, "hello": 0, "first_header_ok": False}
lock = threading.Lock()

def serve(port, fn):
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", port)); s.listen(4)
    def loop():
        while True:
            c, _ = s.accept()
            threading.Thread(target=fn, args=(c,), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()

def ctl(c):
    f = c.makefile("rw", newline="\n")
    for line in f:
        t = line.split()
        if t == ["hello"]:
            state["hello"] += 1
            f.write("hello fa5e0001 FakePad 800x600 0 landscape codecs=h264,hevc\n"); f.flush()
        elif t[:1] == ["codec"]:
            state["codec"] = t[1]; f.write("ok\n"); f.flush()
        elif t[:1] == ["size"]:
            state["size"] = t[1]; f.write("ok\n"); f.flush()
        elif t == ["touch", "on"]:
            state["touch"] = True
            f.write("ok\n"); f.flush()
            def touches():
                time.sleep(1.0)
                for a, x, y in (("down", .25, .25), ("move", .5, .5), ("move", .75, .75), ("up", .75, .75)):
                    f.write("t %s 1 %.3f %.3f\n" % (a, x, y)); f.flush(); time.sleep(0.1)
            threading.Thread(target=touches, daemon=True).start()

def video(c):
    buf = b""
    while True:
        d = c.recv(65536)
        if not d: return
        buf += d
        while len(buf) >= 4:
            n = struct.unpack(">I", buf[:4])[0]
            if len(buf) < 4 + n: break
            msg, buf = buf[4:4 + n], buf[4 + n:]
            au = msg[40:]
            with lock:
                state["msgs"] += 1; state["bytes"] += len(au)
                if state["msgs"] == 1 and au[:4] == b"\0\0\0\1": state["first_header_ok"] = True
                # NAL type 5 = IDR slice
                i = 0
                while True:
                    i = au.find(b"\0\0\1", i)
                    if i < 0 or i + 3 >= len(au): break
                    if au[i + 3] & 31 == 5: state["idr"] += 1; break
                    i += 3

serve(7711, ctl); serve(7710, video)
def done(*a):
    with lock:
        open(out, "w").write(" ".join("%s=%s" % kv for kv in state.items()) + "\n")
    sys.exit(0)
signal.signal(signal.SIGTERM, done)
while True: time.sleep(1)
