#!/bin/bash
set -e

PORT=$(ls /dev/ttyUSB* 2>/dev/null | head -n 1)
if [ -z "$PORT" ]; then
    echo "ERROR: No /dev/ttyUSB* device found!"
    exit 1
fi

sudo chmod 666 "$PORT"

FILES=()
INODES=()
while IFS= read -r line; do
    INODES+=("${line%% *}")
    FILES+=("${line#* }")
done < <(find . -maxdepth 1 -type f -iname "*.mp3" -printf "%i %f\n" | sort -n)

COUNT=${#FILES[@]}
if [ "$COUNT" -eq 0 ]; then
    echo "ERROR: No .mp3 files found in $(pwd)"
    exit 1
fi

CMD_FIFO="/tmp/esp32_cmd_$$.fifo"
mkfifo "$CMD_FIFO"

FFMPEG_PID=""
READER_PID=""
KEY_PID=""
cleanup() {
    [ -n "$FFMPEG_PID" ] && kill "$FFMPEG_PID" 2>/dev/null || true
    [ -n "$READER_PID" ] && kill "$READER_PID" 2>/dev/null || true
    [ -n "$KEY_PID" ] && kill "$KEY_PID" 2>/dev/null || true
    rm -f "$CMD_FIFO"
}
trap cleanup EXIT

exec 3<> "$PORT"
stty -F "$PORT" 460800 cs8 -cstopb -parenb -hupcl -ixon -ixoff -crtscts raw -echo

stdbuf -oL tr -d '\r' <&3 | {
    IP_SHOWN=0
    while IFS= read -r line; do
        [ -z "$line" ] && continue
        if [[ "$line" == IP:* ]]; then
            if [ "$IP_SHOWN" -eq 0 ]; then
                echo "==> ESP32 Wi-Fi Ready: open http://${line#IP:}/<track_num>"
                IP_SHOWN=1
            fi
        elif [[ "$line" == CMD:* ]]; then
            echo "==> [Wi-Fi Command] Selected: ${line#CMD:}"
            echo "${line#CMD:}" > "$CMD_FIFO"
        else
            echo "[ESP32] $line"
        fi
    done
} &
READER_PID=$!

while IFS= read -r key </dev/tty; do
    echo "$key" > "$CMD_FIFO"
done &
KEY_PID=$!

echo "=== MP3 Playlist (Inode Order) ==="
for i in "${!FILES[@]}"; do
    printf "  [%d] inode %-10s | %s\n" "$((i + 1))" "${INODES[$i]}" "${FILES[$i]}"
done
echo "  [0] Stop playback"
echo "==> Waiting for ESP32 Wi-Fi IP..."

while IFS= read -r CHOICE < "$CMD_FIFO"; do
    [ -z "$CHOICE" ] && continue

    if [ "$CHOICE" = "0" ]; then
        [ -n "$FFMPEG_PID" ] && kill "$FFMPEG_PID" 2>/dev/null || true
        FFMPEG_PID=""
        echo "==> Stopped."
        continue
    fi

    if ! [[ "$CHOICE" =~ ^[0-9]+$ ]] || [ "$CHOICE" -lt 1 ] || [ "$CHOICE" -gt "$COUNT" ]; then
        echo "ERROR: Invalid track '$CHOICE' (valid: 0-$COUNT)"
        continue
    fi

    [ -n "$FFMPEG_PID" ] && kill "$FFMPEG_PID" 2>/dev/null || true
    IDX=$((CHOICE - 1))
    echo "==> Playing [$((IDX + 1))/${COUNT}] [inode ${INODES[$IDX]}]: ${FILES[$IDX]}"
    ffmpeg -nostdin -hide_banner -loglevel error -re -i "${FILES[$IDX]}" -f u8 -acodec pcm_u8 -ar 22050 -ac 1 - >&3 &
    FFMPEG_PID=$!
done
