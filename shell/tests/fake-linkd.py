#!/usr/bin/env python3
"""A stand-in for carbonian-linkd with one device on it (tests/cases.sh, case_screend): the socket protocol of docs/link.md, a device FakePad 800x600 whose app
takes `size`, `codec` and `touch on` (and then says a few touches), counts the pictures and the key frames it is sent.
  fake-linkd.py SOCKET RESULT_FILE   (writes its findings to RESULT_FILE when it gets TERM)"""
import os, signal, socket, struct, sys, threading, time

path, out = sys.argv[1], sys.argv[2]
state = {"codec": "", "msgs": 0, "idr": 0, "bytes": 0, "size": "", "touch": False, "hello": 0}
lock = threading.Lock()
subs = []
DEVICE = "device fa5e0001 FakePad 800x600 caps=screen,info codecs=h264,hevc key=usb:9-9"

def handle(c):
    f = c.makefile("rwb", buffering=0)
    line = f.readline().decode().strip()
    verb, _, rest = line.partition(" ")
    if verb == "list":
        c.sendall((DEVICE + "\nend\n").encode())
    elif verb == "watch":
        c.sendall(("up " + DEVICE + "\n").encode())
        while c.recv(1):
            pass
    elif verb == "ctl":
        _id, _, req = rest.partition(" ")
        t = req.split()
        if t == ["hello"]:
            state["hello"] += 1
            c.sendall(b"hello fa5e0001 FakePad 800x600 0 landscape codecs=h264,hevc caps=screen,info\nend\n")
        elif t[:1] == ["size"]:
            state["size"] = t[1]; c.sendall(b"ok\nend\n")
        elif t[:1] == ["codec"]:
            state["codec"] = t[1]; c.sendall(b"ok\nend\n")
        elif t == ["touch", "on"]:
            state["touch"] = True; c.sendall(b"ok\nend\n")
            def touches():
                time.sleep(1.0)
                for a, x, y in (("down", .25, .25), ("move", .5, .5), ("move", .75, .75), ("up", .75, .75)):
                    for s in list(subs):
                        try: s.sendall(("t %s 1 %.3f %.3f\n" % (a, x, y)).encode())
                        except OSError: subs.remove(s)
                    time.sleep(0.1)
            threading.Thread(target=touches, daemon=True).start()
        elif t == ["touch", "off"]:
            c.sendall(b"ok\nend\n")
        else:
            c.sendall(("error unknown " + req + "\nend\n").encode())
    elif verb == "events":
        c.sendall(b"ok\n"); subs.append(c)
        while c.recv(1):
            pass
    elif verb == "video":
        c.sendall(b"ok\n")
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
                    i = 0
                    while True:
                        i = au.find(b"\0\0\1", i)
                        if i < 0 or i + 3 >= len(au): break
                        if au[i + 3] & 31 == 5: state["idr"] += 1; break
                        i += 3

try: os.unlink(path)
except OSError: pass
srv = socket.socket(socket.AF_UNIX); srv.bind(path); srv.listen(8)
def loop():
    while True:
        c, _ = srv.accept()
        threading.Thread(target=handle, args=(c,), daemon=True).start()
threading.Thread(target=loop, daemon=True).start()
def done(*a):
    with lock:
        open(out, "w").write(" ".join("%s=%s" % kv for kv in state.items()) + "\n")
    sys.exit(0)
signal.signal(signal.SIGTERM, done)
while True: time.sleep(1)
