#!/bin/bash
set -e

USBIPD="/mnt/c/Program Files/usbipd-win/usbipd.exe"
FQBN="esp32:esp32:esp32"
BAUD="115200"

# Ensure arduino-cli is in PATH
export PATH="$HOME/.local/bin:$PATH"

# Find project directory (argument -> current dir -> most recently edited subfolder with .ino)
if [ -n "$1" ] && ls "$1"/*.ino >/dev/null 2>&1; then
    PROJECT_DIR="$(realpath "$1")"
elif ls *.ino >/dev/null 2>&1; then
    PROJECT_DIR="$(pwd)"
else
    LATEST_INO=$(find . -maxdepth 2 -name "*.ino" -printf "%T@ %p\n" 2>/dev/null | sort -nr | head -n 1 | cut -d' ' -f2-)
    if [ -n "$LATEST_INO" ]; then
        PROJECT_DIR="$(dirname "$(realpath "$LATEST_INO")")"
    else
        echo "ERROR: No .ino sketch found! Run from a sketch folder or pass one: ./esp32.sh hello_esp32"
        exit 1
    fi
fi

echo "==> Project: $PROJECT_DIR"
cd "$PROJECT_DIR"

# 1. Permanent serial port permissions (one-time)
if ! groups "$USER" | grep -q "\bdialout\b"; then
    echo "==> Adding $USER to dialout group for serial access..."
    sudo usermod -aG dialout "$USER"
fi

# Helper: Auto-bind & attach CH340 (1a86:7523) from Windows into WSL
attach_esp32() {
    "$USBIPD" list 2>/dev/null | grep -E "1a86:7523" | while read -r line; do
        BUSID=$(echo "$line" | awk '{print $1}')
        if echo "$line" | grep -q "Not shared"; then
            echo "==> Requesting admin elevation to bind BUSID $BUSID..."
            powershell.exe -NoProfile -Command "Start-Process 'C:\Program Files\usbipd-win\usbipd.exe' -ArgumentList 'bind --busid $BUSID' -Verb RunAs -Wait"
        fi
        if ! echo "$line" | grep -q "Attached"; then
            "$USBIPD" attach --wsl --busid "$BUSID" >/dev/null 2>&1 || true
        fi
    done
}

# 2. Compile sketch
echo "==> Compiling sketch for $FQBN..."
arduino-cli compile --fqbn "$FQBN" "$PROJECT_DIR"

# 3. Wait for ESP32 (CH340) and attach it
echo "==> Waiting for ESP32 CH340 (1a86:7523) to connect..."
while ! ls /dev/ttyUSB* >/dev/null 2>&1; do
    attach_esp32
    sleep 1
done

PORT=$(ls /dev/ttyUSB* | head -n 1)
sudo chmod 666 "$PORT"
echo "==> Connected on $PORT"

# 4. Flash sketch
echo "==> Flashing to $PORT..."
arduino-cli upload -p "$PORT" --fqbn "$FQBN" "$PROJECT_DIR"
echo "==> Flashed & rebooted!"
sleep 1

# 5. Re-attach just in case USB bounced during reset, then read serial output
attach_esp32
sleep 1
PORT=$(ls /dev/ttyUSB* 2>/dev/null | head -n 1)

if [ -n "$PORT" ]; then
    sudo chmod 666 "$PORT"
    echo "==> Reading serial output on $PORT at ${BAUD} baud (Ctrl+C to exit):"
    stty -F "$PORT" "$BAUD" cs8 -cstopb -parenb -hupcl raw -echo
    cat "$PORT"
else
    echo "==> Flashed and running!"
fi
