#!/bin/bash
set -e

USBIPD="/mnt/c/Program Files/usbipd-win/usbipd.exe"
FQBN="esp32:esp32:esp32"
BAUD="115200"
REPO_ROOT="$(pwd)"

export PATH="$HOME/.local/bin:$PATH"

# Helper: Auto-bind & attach CH340 (1a86:7523) from Windows into WSL
attach_esp32() {
    # Strip Windows \r characters so BUSID and state checks never break
    local usb_list
    usb_list=$("$USBIPD" list 2>/dev/null | tr -d '\r' | grep -E "1a86:7523" || true)

    if [ -z "$usb_list" ]; then
        return 1
    fi

    echo "$usb_list" | while read -r line; do
        BUSID=$(echo "$line" | awk '{print $1}')
        if echo "$line" | grep -q "Not shared"; then
            echo "==> Binding BUSID $BUSID on Windows (accept UAC prompt if shown)..."
            powershell.exe -NoProfile -Command "Start-Process 'C:\Program Files\usbipd-win\usbipd.exe' -ArgumentList 'bind --busid $BUSID' -Verb RunAs -Wait"
        fi
        if ! echo "$line" | grep -q "Attached"; then
            echo "==> Attaching BUSID $BUSID to WSL..."
            "$USBIPD" attach --wsl --busid "$BUSID" || true
        fi
    done
}

# 0. Trigger USB attachment right away so it enumerates while we stage & compile
echo "==> Checking & attaching ESP32 CH340 (1a86:7523)..."
attach_esp32 || true

# 1. Resolve target .ino file (explicit file path -> dir with .ino -> most recently modified .ino)
if [ -n "$1" ] && [ -f "$1" ]; then
    INO_FILE="$(realpath "$1")"
elif [ -n "$1" ] && [ -d "$1" ]; then
    INO_FILE="$(find "$(realpath "$1")" -maxdepth 1 -name "*.ino" -printf "%T@ %p\n" 2>/dev/null | sort -nr | head -n 1 | cut -d' ' -f2-)"
else
    INO_FILE="$(find . -maxdepth 3 -name "*.ino" -printf "%T@ %p\n" 2>/dev/null | sort -nr | head -n 1 | cut -d' ' -f2-)"
    [ -n "$INO_FILE" ] && INO_FILE="$(realpath "$INO_FILE")"
fi

if [ -z "$INO_FILE" ] || [ ! -f "$INO_FILE" ]; then
    echo "ERROR: No .ino file found! Usage: ./esp32.sh path/to/sketch.ino"
    exit 1
fi

SRC_DIR="$(dirname "$INO_FILE")"
PARENT_DIR="$(dirname "$SRC_DIR")"
SKETCH_NAME="$(basename "$INO_FILE" .ino)"

# 2. Stage into a matching folder name so arduino-cli accepts arbitrary .ino filenames
STAGE_ROOT="/tmp/arduino_stage"
STAGE_DIR="${STAGE_ROOT}/${SKETCH_NAME}"
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR"

# Copy parent-level stb-style headers (e.g., ../fuzzy.h) to STAGE_ROOT so "../fuzzy.h" works
find "$PARENT_DIR" -maxdepth 1 -type f \( -name "*.h" -o -name "*.hpp" \) -exec cp {} "$STAGE_ROOT/" \;

# Copy the target .ino and any companion C/C++/header files in the same folder
cp "$INO_FILE" "$STAGE_DIR/${SKETCH_NAME}.ino"

# Copy all headers in SRC_DIR
find "$SRC_DIR" -maxdepth 1 -type f \( -name "*.h" -o -name "*.hpp" \) -exec cp {} "$STAGE_DIR/" \;

# Copy only .c/.cpp files whose matching .h is included in the target .ino
for hdr in $(grep -oE '#include\s+"[^"]+\.h(pp)?"' "$INO_FILE" | sed -E 's/#include\s+"([^"]+)"/\1/'); do
    base="${hdr%.*}"
    [ -f "$SRC_DIR/${base}.c" ] && cp "$SRC_DIR/${base}.c" "$STAGE_DIR/"
    [ -f "$SRC_DIR/${base}.cpp" ] && cp "$SRC_DIR/${base}.cpp" "$STAGE_DIR/"
done

# Also allow passing extra .c/.cpp files explicitly on the CLI: ./esp32.sh FuzzyEsp.ino extra.c
shift || true
for extra in "$@"; do
    [ -f "$extra" ] && cp "$extra" "$STAGE_DIR/"
done

echo "==> Target sketch: $INO_FILE"
echo "==> Staged folder: $STAGE_DIR"

# 3. Permanent serial port permissions (one-time)
if ! groups "$USER" | grep -q "\bdialout\b"; then
    echo "==> Adding $USER to dialout group for serial access..."
    sudo usermod -aG dialout "$USER"
fi

# 4. Compile staged sketch with include paths for root, parent, and source directories
echo "==> Compiling for $FQBN..."
INC_FLAGS="-I${REPO_ROOT} -I${PARENT_DIR} -I${SRC_DIR}"
arduino-cli compile --fqbn "$FQBN" \
    --build-property "compiler.c.extra_flags=${INC_FLAGS}" \
    --build-property "compiler.cpp.extra_flags=${INC_FLAGS}" \
    "$STAGE_DIR"

# 5. Ensure /dev/ttyUSB* is present before flashing
echo "==> Verifying /dev/ttyUSB* connection..."
while ! ls /dev/ttyUSB* >/dev/null 2>&1; do
    attach_esp32 || echo "    (ESP32 1a86:7523 not detected on Windows yet - check USB cable...)"
    sleep 2
done

PORT=$(ls /dev/ttyUSB* | head -n 1)
sudo chmod 666 "$PORT"
echo "==> Connected on $PORT"

# 6. Flash & immediately open raw serial monitor (no DTR/RTS reset hold)
echo "==> Flashing to $PORT..."
arduino-cli upload -p "$PORT" --fqbn "$FQBN" "$STAGE_DIR"
echo "==> Flashed & rebooted! Reading serial output on $PORT at ${BAUD} baud (Ctrl+C to exit):"
stty -F "$PORT" "$BAUD" cs8 -cstopb -parenb -hupcl raw -echo
cat "$PORT"
