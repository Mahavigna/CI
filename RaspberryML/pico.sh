#!/bin/bash
set -e

USBIPD="/mnt/c/Program Files/usbipd-win/usbipd.exe"

# Find project directory (argument -> current dir -> most recently edited subfolder with CMakeLists.txt)
if [ -n "$1" ] && [ -f "$1/CMakeLists.txt" ]; then
    PROJECT_DIR="$(realpath "$1")"
elif [ -f "CMakeLists.txt" ]; then
    PROJECT_DIR="$(pwd)"
else
    LATEST_CMAKE=$(find . -maxdepth 2 -name "CMakeLists.txt" -printf "%T@ %p\n" 2>/dev/null | sort -nr | head -n 1 | cut -d' ' -f2-)
    if [ -n "$LATEST_CMAKE" ]; then
        PROJECT_DIR="$(dirname "$(realpath "$LATEST_CMAKE")")"
    else
        echo "ERROR: No CMakeLists.txt found! Run from a project folder or pass one: ./pico.sh Hello_World"
        exit 1
    fi
fi

echo "==> Project: $PROJECT_DIR"
cd "$PROJECT_DIR"

# 1. Fix picotool permissions permanently (one-time)
PICOTOOL_BIN=$(find ~/.pico-sdk/picotool -name "picotool" -type f | head -n 1)
if [ -n "$PICOTOOL_BIN" ] && [ ! -f "${PICOTOOL_BIN}.real" ]; then
    echo "==> Setting up passwordless picotool..."
    echo "$USER ALL=(ALL) NOPASSWD: ${PICOTOOL_BIN}.real" | sudo tee /etc/sudoers.d/picotool > /dev/null
    sudo chmod 0440 /etc/sudoers.d/picotool
    mv "$PICOTOOL_BIN" "${PICOTOOL_BIN}.real"
    printf "#!/bin/bash\nexec sudo ${PICOTOOL_BIN}.real \"\$@\"\n" > "$PICOTOOL_BIN"
    chmod +x "$PICOTOOL_BIN"
fi

# Helper: Call Windows usbipd.exe directly from WSL
attach_pico() {
    "$USBIPD" list 2>/dev/null | grep -E "2e8a:" | while read -r line; do
        BUSID=$(echo "$line" | awk '{print $1}')
        if echo "$line" | grep -q "Not shared"; then
            powershell.exe -NoProfile -Command "Start-Process 'C:\Program Files\usbipd-win\usbipd.exe' -ArgumentList 'bind --busid $BUSID' -Verb RunAs -Wait"
        fi
        if ! echo "$line" | grep -q "Attached"; then
            "$USBIPD" attach --wsl --busid "$BUSID" || true
        fi
    done
}

# 2. Configure CMakeLists.txt for RP2040 (pico) + USB Serial
sed -i 's/set(PICO_BOARD pico2/set(PICO_BOARD pico/' CMakeLists.txt
sed -i 's/pico_enable_stdio_usb(\([^ ]*\) 0)/pico_enable_stdio_usb(\1 1)/' CMakeLists.txt

# 3. Compile project
echo "==> Building project..."
mkdir -p build
cd build
cmake .. >/dev/null
cmake --build . -j$(nproc)

UF2_FILE=$(find . -maxdepth 1 -name "*.uf2" | head -n 1)
if [ -z "$UF2_FILE" ]; then
    echo "ERROR: No .uf2 file built!"
    exit 1
fi

# 4. Wait for Pico in BOOTSEL mode and attach it
echo "==> Waiting for Pico in BOOTSEL mode (Unplug -> Hold BOOTSEL -> Plug in)..."
while ! lsusb | grep -q "2e8a:0003"; do
    attach_pico
    sleep 1
done

# 5. Flash and reboot
sleep 1.5
echo "==> Flashing $UF2_FILE..."
"$PICOTOOL_BIN" load "$UF2_FILE" -fx
echo "==> Flashed & rebooted! Attaching serial port..."
sleep 2

# 6. Attach running Pico USB Serial & read output
attach_pico
sleep 1
if ls /dev/ttyACM* >/dev/null 2>&1; then
    echo "==> Reading serial output (Ctrl+C to exit):"
    sudo cat /dev/ttyACM0
else
    echo "==> Flashed and running! (Run 'sudo cat /dev/ttyACM0' to read serial)"
fi
