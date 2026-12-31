#!/usr/bin/env python3
"""Drive a CrossPoint-based firmware on the X4 over USB serial.

Records the serial log, sends commands that are appended to a command file,
and saves CMD:SCREENSHOT frames as PNG files (portrait, 480 x 800).

Usage (PlatformIO Python, which has pyserial):
  x4-drive.py --log out/x4-backup/drive.log --cmds out/x4-backup/drive.cmds \
              --shots out/x4-backup/shots [--flash firmware.bin] [--minutes 40]

Append lines to the command file while it runs, for example:
  echo "CMD:KEY NEXT" >> out/x4-backup/drive.cmds
  echo "CMD:SCREENSHOT" >> out/x4-backup/drive.cmds
A line "SLEEP 2.5" waits 2.5 s before the next command.
A line "EXPECT EpubReader 20" waits until that screen is open (20 s at most).

Keys go only to known screens: before each CMD:KEY (but BACK) the script asks
the X4 for its open screen (CMD:SCREEN). On another screen, without an answer,
or when an EXPECT fails, it drops all commands in the file. A blind key once
opened File Transfer and "Join Network" on the X4.
"""
import argparse, glob, os, struct, subprocess, sys, time, zlib


SCREENS = {b"XoEditDetails", b"XoPickName", b"SeriesNumber", b"Home", b"EpubReader", b"EpubReaderMenu", b"EpubReaderChapterSelection", b"XoPanel", b"XoContents", b"XoOptions", b"XoStats", b"XoPrepare",
           b"Library", b"Confirmation", b"FileBrowser", b"Settings", b"SettingsList",
           b"TextSettings", b"EpubReaderClippings", b"EpubReaderBookmarks", b"DictionaryDefinition", b"QrDisplay"}


def write_png(path, width, height, rows):
    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + bytes(r) for r in rows)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    open(path, "wb").write(png)


def save_shot(buf, path):
    # Panel frame: 800 x 480, 100 bytes a row, MSB first, 1 = white.
    w, h = 800, 480
    px = [[255 if buf[y * 100 + x // 8] & (0x80 >> (x % 8)) else 0 for x in range(w)] for y in range(h)]
    # Portrait (as the reader shows it): rotate 90 degrees.
    rows = [[px[h - 1 - y][x] for y in range(h)] for x in range(w)]
    write_png(path, h, w, rows)


def send(port, line):
    try:
        port.write(line + b"\n")
        return port
    except Exception:  # the X4 restarted: open the port again
        return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--log", required=True)
    ap.add_argument("--cmds", required=True)
    ap.add_argument("--shots", required=True)
    ap.add_argument("--flash")
    ap.add_argument("--minutes", type=float, default=40)
    a = ap.parse_args()
    import serial
    os.makedirs(a.shots, exist_ok=True)
    open(a.cmds, "a").close()
    cmd_pos = os.path.getsize(a.cmds)
    log = open(a.log, "ab")
    if a.flash:
        esptool = os.path.expanduser("~/.platformio/packages/tool-esptoolpy/esptool.py")
        port = glob.glob("/dev/cu.usbmodem*")[0]
        r = subprocess.run([sys.executable, esptool, "--chip", "esp32c3", "--port", port, "--no-stub",
                            "write_flash", "0x10000", a.flash], capture_output=True, text=True)
        ok = r.returncode == 0 and "verified" in r.stdout
        log.write(b"[HOST] flash " + (b"ok" if ok else b"FAILED") + b"\n")
        if not ok:
            log.write((r.stdout[-800:] + r.stderr[-800:]).encode())
        log.flush()
    end = time.time() + a.minutes * 60
    s = None
    pending = b""
    shot_n = len(glob.glob(os.path.join(a.shots, "*.png")))
    wait_until = 0.0
    recent = b""       # the last output, for the answer to CMD:SCREEN
    asked = None       # (what to do with the answer, time limit, time of the last question)
    while time.time() < end:
        if s is None:
            ps = glob.glob("/dev/cu.usbmodem*")
            if not ps:
                time.sleep(0.1)
                continue
            try:
                s = serial.Serial(ps[0], 115200, timeout=0.2)
            except Exception:
                time.sleep(0.2)
                continue
        # The answer to CMD:SCREEN
        if asked:
            line, limit, last = asked
            i = recent.rfind(b"SCREEN_IS ")
            j = recent.find(b"\n", i)
            screen = recent[i + 10:j].strip() if i >= 0 and j > 0 else None
            expect = line.split()[1] if line.startswith(b"EXPECT ") else None
            if screen is not None and (screen == expect if expect else screen in SCREENS):
                asked = None
                if not expect:
                    log.write(b"[HOST] send " + line + b" on " + screen + b"\n")
                    if line.startswith(b"BURST "):  # BURST count seconds KEY
                        _, count, gap, key = line.split()
                        for _ in range(int(count)):
                            if s is not None:
                                s = send(s, b"CMD:KEY " + key)
                            time.sleep(float(gap))
                    else:
                        s = send(s, line)
            elif time.time() > limit:
                asked = None
                cmd_pos = os.path.getsize(a.cmds)
                log.write(b"[HOST] STOPPED: %s, the screen is %s; the other commands are dropped\n"
                          % (line, screen if screen is not None else b"unknown"))
                log.flush()
            elif time.time() - last > 0.7:
                recent = b""
                asked = (line, limit, time.time())
                s = send(s, b"CMD:SCREEN")
        # Commands
        elif time.time() >= wait_until and os.path.getsize(a.cmds) > cmd_pos:
            with open(a.cmds, "rb") as f:
                f.seek(cmd_pos)
                line = f.readline()
            if line.endswith(b"\n"):
                cmd_pos += len(line)
                line = line.strip()
                if line.startswith(b"SLEEP "):
                    wait_until = time.time() + float(line[6:])
                elif line.startswith((b"EXPECT ", b"BURST ")) or (line.startswith(b"CMD:KEY ") and line != b"CMD:KEY BACK"):
                    words = line.split()
                    limit = float(words[2]) if line.startswith(b"EXPECT ") and len(words) > 2 else 3.0
                    recent = b""
                    asked = (line, time.time() + limit, 0.0)
                elif line:
                    log.write(b"[HOST] send " + line + b"\n")
                    log.flush()
                    try:
                        s.write(line + b"\n")
                    except Exception:
                        s = None
                        continue
        if s is None:
            continue
        try:
            b = s.read(4096)
        except Exception:
            s = None
            continue
        if not b:
            continue
        pending += b
        recent = (recent + b)[-4096:]
        # Screenshots: SCREENSHOT_START:<n>\n <n bytes> SCREENSHOT_END
        while True:
            i = pending.find(b"SCREENSHOT_START:")
            if i < 0:
                keep = max(0, len(pending) - 32)
                log.write(pending[:keep])
                pending = pending[keep:]
                break
            log.write(pending[:i])
            nl = pending.find(b"\n", i)
            if nl < 0:
                pending = pending[i:]
                break
            n = int(pending[i + 17:nl])
            if len(pending) < nl + 1 + n:
                pending = pending[i:]
                deadline = time.time() + 10
                while len(pending) < (nl - i) + 1 + n and time.time() < deadline:
                    pending += s.read(65536)
                nl = pending.find(b"\n")
                i = 0
                if len(pending) < nl + 1 + n:
                    log.write(b"[HOST] screenshot incomplete\n")
                    pending = pending[nl + 1:]
                    break
            data = pending[nl + 1:nl + 1 + n]
            pending = pending[nl + 1 + n:]
            shot_n += 1
            path = os.path.join(a.shots, "shot%03d.png" % shot_n)
            save_shot(data, path)
            log.write(("[HOST] screenshot %s\n" % path).encode())
        log.flush()
    log.write(pending)
    log.close()


if __name__ == "__main__":
    main()
