"""Minimal stand-in for pyserial, used only by tests/sim_device.py.

Opens a pseudo-terminal path in raw mode; supports the attributes and methods
moose30_host.Link uses (port, baudrate, timeout, dtr, rts, open, read, write, close).
"""

import os
import select
import termios
import tty


class Serial:
    def __init__(self):
        self.port = None
        self.baudrate = 115200
        self.timeout = None
        self.dtr = True
        self.rts = True
        self.fd = None

    def open(self):
        self.fd = os.open(self.port, os.O_RDWR | os.O_NOCTTY)
        tty.setraw(self.fd)
        attrs = termios.tcgetattr(self.fd)
        attrs[3] &= ~termios.ECHO
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)

    def read(self, n):
        ready, _, _ = select.select([self.fd], [], [], self.timeout)
        if not ready:
            return b""
        try:
            return os.read(self.fd, n)
        except OSError:
            return b""

    def write(self, data):
        view = memoryview(data)
        while view:
            written = os.write(self.fd, view)
            view = view[written:]
        return len(data)

    def close(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None
