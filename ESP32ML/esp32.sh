#!/bin/bash
set -e

USBIPD="/mnt/c/Program Files/usbipd-win/usbipd.exe"
FQBN="esp32:esp32:esp32"
BAUD="115200"
REPO_ROOT="$(pwd)"

export PATH="$HOME/.local/bin:$PATH"

# Parse mode flag (--sim | -s | sim) and collect positional args
SIM_MODE=0
ARGS=()
for arg in "$@"; do
    case "$arg" in
        --sim|-s|sim)
            SIM_MODE=1
            ;;
        *)
            ARGS+=("$arg")
            ;;
    esac
done
set -- "${ARGS[@]}"

# Helper: Auto-bind & attach CH340 (1a86:7523) from Windows into WSL
attach_esp32() {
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

# 0. Trigger USB attachment right away only when targeting hardware
if [ "$SIM_MODE" -eq 0 ]; then
    echo "==> Checking & attaching ESP32 CH340 (1a86:7523)..."
    attach_esp32 || true
fi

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
    echo "ERROR: No .ino file found! Usage: ./esp32.sh [--sim] path/to/sketch.ino [extra.c ...]"
    exit 1
fi

SRC_DIR="$(dirname "$INO_FILE")"
PARENT_DIR="$(dirname "$SRC_DIR")"
SKETCH_NAME="$(basename "$INO_FILE" .ino)"

# 2. Stage into a matching folder name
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

# Also allow passing extra .c/.cpp files explicitly on the CLI
shift || true
for extra in "$@"; do
    [ -f "$extra" ] && cp "$extra" "$STAGE_DIR/"
done

echo "==> Target sketch: $INO_FILE"
echo "==> Staged folder: $STAGE_DIR"

INC_FLAGS="-I${STAGE_DIR} -I${STAGE_ROOT} -I${REPO_ROOT} -I${PARENT_DIR} -I${SRC_DIR}"

# ============================================================================
# BRANCH A: Desktop Simulation (--sim / -s / sim)
# ============================================================================
if [ "$SIM_MODE" -eq 1 ]; then
    SIM_BIN="${STAGE_DIR}/${SKETCH_NAME}_sim"
    echo "==> Compiling desktop simulation (-DSIMULATION)..."

    C_SRCS=("$STAGE_DIR"/*.c)
    CPP_SRCS=("$STAGE_DIR"/*.cpp)
    OBJ_FILES=()

    # Compile any .c files with gcc so C-specific code (like airfoil_core.c) compiles cleanly
    if [ -e "${C_SRCS[0]}" ]; then
        for cfile in "${C_SRCS[@]}"; do
            obj="${cfile}.o"
            gcc -O2 -DSIMULATION $INC_FLAGS -c "$cfile" -o "$obj"
            OBJ_FILES+=("$obj")
        done
    fi

    # Compile any .cpp files with g++
    if [ -e "${CPP_SRCS[0]}" ]; then
        for cppfile in "${CPP_SRCS[@]}"; do
            obj="${cppfile}.o"
            g++ -O2 -DSIMULATION $INC_FLAGS -c "$cppfile" -o "$obj"
            OBJ_FILES+=("$obj")
        done
    fi

    # Compile .ino as C++, reset language mode with -x none before passing .o files to linker
    g++ -O2 -DSIMULATION $INC_FLAGS -x c++ "$STAGE_DIR/${SKETCH_NAME}.ino" -x none "${OBJ_FILES[@]}" -lOpenCL -lm -o "$SIM_BIN"

    echo "==> Running desktop simulation:"
    "$SIM_BIN"
    exit 0
fi

# ============================================================================
# BRANCH B: ESP32 Hardware Build, Flash & Monitor
# ============================================================================
if ! groups "$USER" | grep -q "\bdialout\b"; then
    echo "==> Adding $USER to dialout group for serial access..."
    sudo usermod -aG dialout "$USER"
fi

echo "==> Compiling for $FQBN..."
arduino-cli compile --fqbn "$FQBN" \
    --build-property "compiler.c.extra_flags=${INC_FLAGS}" \
    --build-property "compiler.cpp.extra_flags=${INC_FLAGS}" \
    "$STAGE_DIR"

echo "==> Verifying /dev/ttyUSB* connection..."
while ! ls /dev/ttyUSB* >/dev/null 2>&1; do
    attach_esp32 || echo "    (ESP32 1a86:7523 not detected on Windows yet - check USB cable...)"
    sleep 2
done

PORT=$(ls /dev/ttyUSB* | head -n 1)
sudo chmod 666 "$PORT"
echo "==> Connected on $PORT"

echo "==> Flashing to $PORT..."
arduino-cli upload -p "$PORT" --fqbn "$FQBN" "$STAGE_DIR"
echo "==> Flashed & rebooted! Reading serial output on $PORT at ${BAUD} baud (Ctrl+C to exit):"
stty -F "$PORT" "$BAUD" cs8 -cstopb -parenb -hupcl raw -echo
cat "$PORT"
