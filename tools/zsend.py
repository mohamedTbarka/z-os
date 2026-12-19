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

A terminal must be the window in front in Z.
"""
import os
import re
import socket
import sys
import termios
import time

PROMPTS = (b"Z> ", b"..> ")
ERROR = re.compile(rb"line \d+: [^\r\n]*|\*\*\* [^\r\n]*")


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
            got += chunk
            end = time.time() + timeout
            if got.rstrip(b" ").endswith((b"Z>", b"..>")) and got.endswith(b" "):
                return got
        else:
            time.sleep(0.002)
    raise TimeoutError("no prompt came back after: " + line[:60])


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    port = Port(argv[1])
    port.read()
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
