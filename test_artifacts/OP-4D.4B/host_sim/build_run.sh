#!/usr/bin/env bash
# OP-4D.4B.4 源码级同源仿真：编译 + 运行
#   用法: build_run.sh <源码目录(含 mic_adc.cpp/h)> <标签>
#   例:   build_run.sh /home/hqb/projects/esp32-voice-ai/firmware/esp32/src/audio AFTER
#         build_run.sh /tmp/baseline_src BEFORE
set -o pipefail

SRC="$1"
TAG="$2"

PROJ=/home/hqb/projects/esp32-voice-ai
ST=/mnt/c/Users/HQB/AppData/Roaming/Tencent/Marvis/User/oAN1i2dgrKQsqQ1tVbNPeSmerh10/workspace/conv_90eba22dc5de40a799cdc140e81f6ced/temp/host_sim
OUT=/tmp/sim4b4_out/$TAG
BIN=/tmp/sim4b4_$TAG

mkdir -p "$OUT"

cd "$PROJ" || exit 1

echo "=== [$TAG] 编译：$SRC/mic_adc.cpp（正式源码原样，无逻辑复刻）==="
g++ -std=gnu++17 -O2 -Wall -Wextra \
    -I "$SRC" \
    -I "$ST/stub" \
    "$ST/harness.cpp" \
    "$SRC/mic_adc.cpp" \
    -o "$BIN"
RC=$?
if [ $RC -ne 0 ]; then
    echo "BUILD_FAILED[$TAG] rc=$RC"
    exit 1
fi
echo "BUILD_OK[$TAG]"

echo
"$BIN" "$OUT"
echo "CSV: $OUT"
