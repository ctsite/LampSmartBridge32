# tools

## Capturing what a lamp's app and remote send

The lamp has no way to answer, so everything the bridge needs to know comes from listening to the phone app and the remote: which encoding they use, the ID the lamp is paired with, the values each button sends, and how long each command is repeated.

1. Build and flash the capture firmware (ESP-IDF v5.5, classic ESP32). Keep the build directory on a local disk:

   ```sh
   . ~/esp/esp-idf-v5.5.5/export.sh
   B=~/esp/build/lsb-scanner
   idf.py -C tools/scanner -B $B -DSDKCONFIG=$B/sdkconfig -DIDF_TARGET=esp32 build
   idf.py -C tools/scanner -B $B -DSDKCONFIG=$B/sdkconfig -p /dev/cu.usbserial-XXXX flash
   ```

2. Record its output while pressing buttons in the app or on the remote, a few seconds apart, with the phone or remote next to the board:

   ```sh
   python3 tools/capture.py --port /dev/cu.usbserial-XXXX --out capture.log --seconds 600
   ```

   It needs pyserial (ESP-IDF's Python environment has it).

3. Decode it:

   ```sh
   python3 tools/decode_capture.py capture.log            # lamp frames, in order
   python3 tools/decode_capture.py --near -60 capture.log # plus anything else that loud
   python3 tools/decode_capture.py --selftest             # decoders against published frames
   ```

The firmware prints `ADV+` when a distinct advertisement first appears and `ADV-` when it hasn't been heard for 1.5 s, with how many copies arrived (`n`) and over how long (`first` to `last`, in ms since boot). Adverts quieter than −80 dBm are counted but not logged. `HB` lines every 10 s show that it is alive.

A capture contains the ID the lamp is paired with, and anyone in radio range who knows it can control the lamp. Don't commit captures (`capture*.log` is ignored).
