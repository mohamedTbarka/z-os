#!/usr/bin/env python3
"""Send .zc files to a running Z through its serial port.

Z reads the serial port as if it were the keyboard of the window in front,
and defining a function or a variable again replaces the old one. So a file
sent here is compiled on the spot: change a program, send it, run it again.

The lines go one at a time; each waits for the prompt to come back, so
nothing is lost while Z compiles. Sending stops at the first error.

    tools/zsend.py build/serial.sock sys/lila.zc      Z running in QEMU (make live)
    tools/zsend.py /dev/ttyS0 sys/lila.zc             Z in another VM, over a serial cable
    tools/zsend.py /dev/ttyS0 -e 'Lila;'              one line, typed for you
    tools/zsend.py /dev/ttyS0 --get hello hello.zc    a file written with Edit in Z
    tools/zsend.py /dev/ttyS0 --put hello hello.zc    and back into Z, after a reboot
    tools/zsend.py /dev/ttyS0 --keep ~/zfiles         keep what Bouderbala carries

A terminal must be the window in front in Z, except for --keep: that one
only listens. When Z has no khzana on a hard disk (or with Carry(1); in Z),
Bouderbala, one of its daemons, sends each file saved with Edit over the
serial port, and --keep writes it into DIR.
"""
import os
import re
import socket
import sys
import termios
import time

PROMPTS = (b"Z> ", b"..> ")
ERROR = re.compile(rb"line \d+: [^\r\n]*|\*\*\* [^\r\n]*")
FRAME = re.compile(rb"\x02ZFILE (\S+) (\d+) (\d+)\r?\n(.*?)\x03\r?\n?", re.S)


class Port:
    def __init__(self, path):
        if path.endswith(".sock"):
            self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            self.sock.connect(path)
            self.sock.setblocking(False)
            self.fd = None
        else:
            self.sock = None
            self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
            attr = termios.tcgetattr(self.fd)
            attr[0] = attr[1] = attr[3] = 0                     # raw
            attr[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
            attr[4] = attr[5] = termios.B115200
            termios.tcsetattr(self.fd, termios.TCSANOW, attr)

    def write(self, data):
        if self.sock:
            self.sock.sendall(data)
        else:
            while data:
                try:
                    data = data[os.write(self.fd, data):]
                except BlockingIOError:
                    time.sleep(0.001)

    def read(self):
        try:
            return self.sock.recv(4096) if self.sock else os.read(self.fd, 4096)
        except (BlockingIOError, InterruptedError):
            return b""


def send_line(port, line, timeout):
    """Type one line; return what Z answered, up to its next prompt."""
    port.write(line.encode() + b"\r")
    got = b""
    end = time.time() + timeout
    while time.time() < end:
        chunk = port.read()
        if chunk:
            got = FRAME.sub(b"", got + chunk)  # a file Bouderbala carries is not an answer
            end = time.time() + timeout
            if got.rstrip(b" ").endswith((b"Z>", b"..>")) and got.endswith(b" "):
                return got
        else:
            time.sleep(0.002)
    raise TimeoutError("no prompt came back after: " + line[:60])


def get(port, name, path):
    """Fetch a file kept in Z's memory, by having Z print it."""
    try:
        answer = send_line(port, 'Type("%s");' % name, 10)
    except TimeoutError:
        print("Z does not answer. Is Z running, with a terminal in front?")
        return 1
    text = answer.decode(errors="replace").replace("\r\n", "\n")
    text = text.split("\n", 1)[1] if "\n" in text else ""
    if text.endswith("Z> "):
        text = text[:-3]
    if text.startswith("no file "):
        print("Z has no file " + name)
        return 1
    if not text.endswith("\n"):
        text += "\n"
    with open(path, "w") as f:
        f.write(text)
    print("%s: %d lines written to %s" % (name, text.count("\n"), path))
    return 0


def put(port, name, path):
    """Bring a file back into Z's memory, one line at a time."""
    def quoted(s):
        return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'
    with open(path) as f:
        lines = f.read().split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    try:
        send_line(port, "FlPut(%s, 0);" % quoted(name), 10)
        for line in lines:
            answer = send_line(port, "FlPut(%s, %s);" % (quoted(name), quoted(line)), 10)
            error = ERROR.search(answer)
            if error:
                print("Z says: " + error.group().decode(errors="replace"))
                return 1
    except TimeoutError:
        print("Z does not answer. Is Z running, with a terminal in front?")
        return 1
    print("%s: %d lines put into Z as %s; Edit(\"%s\"); opens it" % (path, len(lines), name, name))
    return 0


def keep(port, folder):
    """Listen, and write every file Bouderbala carries into folder."""
    os.makedirs(folder, exist_ok=True)
    pending, buf = {}, b""
    print("Listening; files saved with Edit in Z land in %s. Ctrl+C stops." % folder, flush=True)
    while True:
        chunk = port.read()
        if not chunk:
            time.sleep(0.01)
            continue
        buf += chunk
        while True:
            m = FRAME.search(buf)
            if not m:
                break
            buf = buf[m.end():]
            name = re.sub(r"[^A-Za-z0-9_.-]", "_", m.group(1).decode(errors="replace"))
            off, total = int(m.group(2)), int(m.group(3))
            data = m.group(4).replace(b"\r\n", b"\n")
            if off == 0:
                pending[name] = b""
            pending[name] = pending.get(name, b"") + data
            if len(pending[name]) >= total:
                path = os.path.join(folder, name if name.endswith(".zc") else name + ".zc")
                with open(path, "wb") as f:
                    f.write(pending.pop(name))
                print("%s  %s, %d bytes" % (time.strftime("%H:%M:%S"), path, total), flush=True)
        if b"\x02" not in buf:
            buf = b""                       # what windows print: not ours to keep
        elif len(buf) > 65536:
            buf = buf[buf.rindex(b"\x02"):]


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    port = Port(argv[1])
    port.read()
    if argv[2] == "--get":
        return get(port, argv[3], argv[4] if len(argv) > 4 else argv[3] + ".zc")
    if argv[2] == "--put":
        return put(port, argv[3], argv[4] if len(argv) > 4 else argv[3] + ".zc")
    if argv[2] == "--keep":
        try:
            return keep(port, os.path.expanduser(argv[3] if len(argv) > 3 else "zfiles"))
        except KeyboardInterrupt:
            return 0
    lines = []
    if argv[2] == "-e":
        lines = [" ".join(argv[3:])]
    else:
        for name in argv[2:]:
            with open(name) as f:
                for line in f:
                    line = line.rstrip("\n")
                    if line.strip() and not line.strip().startswith("//"):
                        lines.append(line)
    start = time.time()
    for n, line in enumerate(lines, 1):
        try:
            answer = send_line(port, line, 10)
        except TimeoutError:
            print("Z does not answer on %s. Is Z running, with a terminal in front,"
                  " and the serial cable connected?" % argv[1])
            return 1
        error = ERROR.search(answer)
        if error:
            print("stopped at line %d of what was sent: %s" % (n, line.strip()))
            print("Z says: " + error.group().decode(errors="replace"))
            return 1
        if argv[2] == "-e":
            out = answer.decode(errors="replace").split("\n", 1)
            if len(out) > 1:
                sys.stdout.write(out[1].rsplit("Z> ", 1)[0])
    if argv[2] != "-e":
        print("%d lines sent in %.1f s" % (len(lines), time.time() - start))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
