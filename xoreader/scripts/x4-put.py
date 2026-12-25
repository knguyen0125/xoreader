#!/usr/bin/env python3
"""Sends files to the SD card of the X4 over USB (firmware with CMD:PUT, about 8 KB in a second).

    ~/.platformio/penv/bin/python scripts/x4-put.py FILE /folder/on/the/card/name [FILE NAME...]

No log recorder may run (scripts/x4-session.sh). A file that exists on the card is
not replaced.
"""
import glob, os, re, sys, time
import serial

port = serial.Serial(glob.glob("/dev/cu.usbmodem*")[0], 115200, timeout=0.02)


def wait(words, limit):
    buf, end = b"", time.time() + limit
    while time.time() < end:
        buf += port.read(port.in_waiting or 1)
        for w in words:
            if w in buf:
                return w, buf
    return None, buf


for source, name in zip(sys.argv[1::2], sys.argv[2::2]):
    data, start = open(source, "rb").read(), time.time()
    port.reset_input_buffer()
    port.write(b"CMD:PUT put.bin %d\n" % len(data))
    if wait([b"PUT_GO", b"PUT_ERR"], 6)[0] != b"PUT_GO":
        sys.exit("the X4 does not take a file: is the firmware new enough?")
    for at in range(0, len(data), 200):
        port.write(data[at:at + 200])
        if wait([b".", b"!"], 6)[0] != b".":
            sys.exit("%s: stopped at byte %d of %d" % (source, at, len(data)))
    wait([b"PUT_OK", b"PUT_ERR"], 6)
    port.write(b"CMD:LS /dictionaries/xo-test\n")
    size = re.search(rb"LS put\.bin (\d+)", wait([b"\0never"], 1.5)[1])
    if not size or int(size[1]) != len(data):
        sys.exit("%s: the card has %s of %d bytes" % (source, size and size[1].decode(), len(data)))
    port.write(b"CMD:MV /dictionaries/xo-test/put.bin|%s\n" % name.encode())
    moved = wait([b"MV_OK", b"MV_FAILED"], 6)[0] == b"MV_OK"
    print("%s: %d bytes in %.0f s, %s" % (os.path.basename(source), len(data), time.time() - start, "at " + name if moved else "NOT moved to " + name), flush=True)
