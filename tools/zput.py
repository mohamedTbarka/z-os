#!/usr/bin/env python3
"""Put files on the desktop of a running Z, through its second serial port.

Bouderbala, one of Z's daemons, listens on COM2 and takes in what comes:
the file lands on the desktop (a PDF as a scroll that Azima reads) and in
the khzana when there is one. Nothing needs to be typed in Z.

    tools/zput.py build/serial2.sock doc.pdf notes.txt   Z running in QEMU (make live)
    tools/zput.py /dev/ttyS1 doc.pdf                     Z in another VM, on a serial cable

From Windows, tools/windows/z-send.ps1 does the same, from the Send to menu.

The protocol, line by line (sys/desk.zc has it too):
    ZPUT size hash name    ->  OK 0 | NO reason
    D offset length hash   followed by length bytes  ->  OK next | RE offset
    END                    ->  DONE | BAD
hash is FNV-1a over 64 bits, shifted right by one: Hash() in Z.
"""
import os
import socket
import sys
import termios
import time

PART = 8192
MASK = (1 << 64) - 1


def fnv(data):
    h = 0xCBF29CE484222325
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & MASK
    return h >> 1


class Port:
    def __init__(self, path):
        self.got = b""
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
            return
        while data:
            try:
                data = data[os.write(self.fd, data):]
            except BlockingIOError:
                time.sleep(0.001)

    def line(self, timeout):
        """The next line Z sends, or None after timeout seconds of silence."""
        end = time.time() + timeout
        while b"\n" not in self.got:
            try:
                chunk = self.sock.recv(4096) if self.sock else os.read(self.fd, 4096)
            except (BlockingIOError, InterruptedError):
                chunk = b""
            if chunk:
                self.got += chunk
                continue
            if time.time() > end:
                return None
            time.sleep(0.002)
        line, _, self.got = self.got.partition(b"\n")
        return line.strip().decode("ascii", "replace")


def put(port, path):
    data = open(path, "rb").read()
    name = os.path.basename(path).replace(" ", "_")
    for _ in range(3):
        port.write(b"ZPUT %d %d %s\n" % (len(data), fnv(data), name.encode("utf-8", "replace")))
        answer = port.line(5)
        if answer is not None:
            break
    else:
        print("%s: Z does not answer. Is it running, with Bouderbala present (Mlouk;)?" % path)
        return False
    if answer.startswith("NO"):
        print("%s: Z refused it: %s" % (path, answer[3:]))
        return False
    off = 0
    start = time.time()
    while off < len(data):
        part = data[off:off + PART]
        port.write(b"D %d %d %d\n" % (off, len(part), fnv(part)) + part)
        answer = port.line(5)
        if answer is None:
            continue                    # lost on the way: the same part again
        if answer.startswith(("OK ", "RE ")):
            off = int(answer.split()[1])
        sys.stdout.write("\r%s: %d of %d KiB" % (path, off // 1024, len(data) // 1024))
        sys.stdout.flush()
    port.write(b"END\n")
    answer = port.line(15)
    took = time.time() - start
    print("\r%s: %d KiB in %.1f s, %s" % (path, len(data) // 1024, took,
                                         "on the desktop of Z" if answer == "DONE" else "lost (%s)" % answer))
    return answer == "DONE"


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    port = Port(sys.argv[1])
    ok = all([put(port, path) for path in sys.argv[2:]])
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
