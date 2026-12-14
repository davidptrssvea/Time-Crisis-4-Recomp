"""Regression test for local cabinet pacing. Run with the path to a built tc4link.dll."""
import ctypes as C
import mmap
import os
from pathlib import Path
import struct
import sys
import time
import uuid


def check_local_clock(dll):
    # Simulate the other cabinet in the same process. No game files or network required.
    ring = 16 + 128 * 1088
    name = "Local\\TC4-" + uuid.uuid4().hex
    os.environ.update(TC4_LINK_SIDE="1", TC4_LINK_LOCAL="1", TC4_LINK_ID=name)
    with mmap.mmap(-1, 2 * ring + 8 + 96, tagname=name) as shared:
        packet = C.CDLL(str(Path(dll).resolve())).tc4link
        packet.argtypes = [C.c_void_p] + [C.c_uint] * 7 + [C.POINTER(C.c_uint)]
        ram = (C.c_ubyte * 32)()
        result = C.c_uint()

        def call(fn, tick, count=0):
            assert packet(ram, fn, 0x365700, 0, count, 0, 0x7510, tick, C.byref(result)) == 1
            assert result.value == 1

        # P2 consumes each burst but only sends once per tick. The old
        # packet-count limiter slept for 130 ms on virtually every P1 send.
        started = time.monotonic()
        for elapsed in range(1, 121):
            struct.pack_into("<4I", shared, ring, elapsed, elapsed, 1, elapsed)
            tick = (0xfffffff0 + elapsed) & 0xffffffff
            for _ in range(3):
                call(0x363eb0, tick, 16)
                call(0x363d60, tick)
                tail, _, _, clock = struct.unpack_from("<4I", shared)
                assert clock == elapsed
                struct.pack_into("<I", shared, 4, tail)
        assert tail == 360 and time.monotonic() - started < 2
        # Give P1 a genuine lead of five ticks. A stalled, still-connected
        # peer should cause one bounded wait instead of a permanent freeze.
        call(0x363eb0, tick + 5, 16)
        started = time.monotonic()
        call(0x363d60, tick + 5)
        assert 0.09 < time.monotonic() - started < 2
        tail, _, _, clock = struct.unpack_from("<4I", shared)
        assert tail == 361 and clock == 125
        # Dropping the ready flag prevents queuing to a closed cabinet.
        struct.pack_into("<I", shared, ring + 8, 0)
        call(0x363eb0, 150, 16)
        call(0x363d60, 150)
        assert struct.unpack_from("<I", shared)[0] == tail
        print("PASS local P1 burst traffic, tick rollover, bounded pacing and peer shutdown")


if __name__ == "__main__":
    check_local_clock(sys.argv[1])
