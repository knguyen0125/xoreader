# X4 spike

A test firmware that measures the XOReader engine on the Xteink X4 (ESP32-C3). It is not a reader: no menus, no settings, no sleep.

At boot it:

1. Starts the display, the buttons and the SD card, and loads the `.cpfont` files from `/xo/fonts`.
2. Opens `/xo/book.epub` (or the first `.epub` in `/xo`) and lays out the first chapter into `/xo/cache`. Other chapters are laid out on the press that needs them, after a "Preparing chapter…" box, as CrossPoint does. A chapter in the cache loads in about 50 ms, with no box. Compressed chapters, CSS files and images are first extracted to `/xo/cache` once.
3. Runs a benchmark (text pages, chapters 5–7, the image pages of chapter VIII, the title page, then 5 prepared turns) and logs heap, memory-block peaks and times over USB serial (115200 baud).
4. Waits for presses. While it waits, it prepares the next page and draws its first pass.

Buttons: Down or Right = next page, Up or Left = previous page, Confirm = log heap and font cache now.

## Log lines

| Tag | Content |
|---|---|
| `[MEM]` | Free heap, minimum free heap since boot, largest free block, at each step; the memory blocks and whether they fit |
| `[FONT]` | Font files; font memory and cache hits and misses |
| `[BOOK]` | Chapters, CSS rules, open time, book and stylesheet block peaks |
| `[LAYOUT]` | Each chapter layout: reason (`boot`, `on press`, `next chapter, cached`, `benchmark`), pages, time, unzip time, layout block peak, minimum heap |
| `[PREP]` | Preparation of the next page while the device waits |
| `[INPUT]` | Each press and what the spike did with it (turn, dropped and why, kept during the gray pass) |
| `[PAGE]` | Each page: pass and refresh times, glyph store use, and whether the draw list was used |
| `[TURN]` | Press to refresh start and press to page done, with each part |
| `[WAIT]` | Time until the "Preparing chapter…" box shows |
| `[CACHE]` | Files removed from `/xo/cache` at boot (test build `x4-cold` only) |
| `[ERR]`, `[MSG]` | Errors and messages |

If the memory blocks do not fit, the spike stops before it allocates them and logs by how much they are too large. That is a result, not a crash.

## Procedure

Warning: Do not flash this firmware on an X4 that needed the "Xteink Unlocker". CrossPoint's README says that other firmware can brick a USB-locked device.

Note: The commands flash only the app at 0x10000. The bootloader, the partition table and the CrossPoint settings (NVS) do not change. The partition table in this folder is a copy of CrossPoint's.

1. Make the `/xo` folder in `out/sd/xo` and copy it to the SD card root:

   ```sh
   scripts/stage-x4-sd.sh                 # the SE feature test book, or: scripts/stage-x4-sd.sh <book>.epub
   cp -R out/sd/xo /Volumes/<SD>/
   ```

2. Build the firmware:

   ```sh
   cd device/x4-spike && ~/.platformio/penv/bin/pio run -e x4
   ```

3. Connect the X4 with USB-C and wake it. Find the port: `ls /dev/cu.usbmodem*`.
4. Back up the whole flash once (about 3 minutes). Keep the file.

   ```sh
   ESPTOOL="$HOME/.platformio/penv/bin/python $HOME/.platformio/packages/tool-esptoolpy/esptool.py"
   $ESPTOOL --chip esp32c3 --port /dev/cu.usbmodemXXXX read_flash 0 0x1000000 x4-backup.bin
   ```

5. Make the X4 boot the first app slot. CrossPoint may run from the second slot after an over-the-air update.

   ```sh
   $ESPTOOL --chip esp32c3 --port /dev/cu.usbmodemXXXX erase_region 0xe000 0x2000
   ```

6. Flash the spike app:

   ```sh
   $ESPTOOL --chip esp32c3 --port /dev/cu.usbmodemXXXX --baud 921600 write_flash 0x10000 .pio/build/x4/firmware.bin
   ```

7. Read the log, then turn some pages:

   ```sh
   ~/.platformio/penv/bin/pio device monitor -b 115200 | tee x4-spike.log
   ```

8. Restore CrossPoint with one of these:
   - The web flasher: https://crosspointreader.com/#flash-tools
   - Your own CrossPoint build: `write_flash 0x10000 <crosspoint firmware.bin>`
   - The backup: `$ESPTOOL --chip esp32c3 --port /dev/cu.usbmodemXXXX write_flash 0 x4-backup.bin`

## The CrossPoint baseline (no flashing)

CrossPoint release builds log a `[MEM]` line every 10 seconds (free heap, minimum free heap, largest block). To get CrossPoint's numbers for the same book, connect the X4 with CrossPoint on it, open the book, and run step 7.

## Cold-cache test build

`pio run -e x4-cold` builds a variant that clears `/xo/cache` at every boot and skips the benchmark. Use it to feel first-time use of a book. Flash `-e x4` again after the test.
