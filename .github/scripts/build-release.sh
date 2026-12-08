#!/bin/sh
# Builds the firmware and merges it into one image. Runs inside the ESP-IDF
# container: PROJECT_VER and TARGET come from the release workflow.
set -e

. "$IDF_PATH/export.sh"

idf.py -DPROJECT_VER="$PROJECT_VER" set-target "$TARGET"
idf.py build

cd build

# The offsets and the flash parameters come from flash_args. The flash mode and
# the frequency must be kept exactly as the build configured them: rewriting the
# image headers to another mode makes the bootloader unreadable for the chip.
# The size from the build is "detect", which esptool rejects for merge-bin.
flags=$(head -n 1 flash_args)
mode=$(echo "$flags" | sed -n 's/.*--flash-mode \([^ ]*\).*/\1/p')
freq=$(echo "$flags" | sed -n 's/.*--flash-freq \([^ ]*\).*/\1/p')
size=$(echo "$flags" | sed -n 's/.*--flash-size \([^ ]*\).*/\1/p')
[ "$size" = "detect" ] && size=4MB
args=$(tail -n +2 flash_args | tr '\n' ' ')

mkdir -p ../dist
python -m esptool --chip "$TARGET" merge-bin \
    -o "../dist/EvLamp-$PROJECT_VER-$TARGET.bin" \
    --flash-mode "$mode" --flash-freq "$freq" --flash-size "$size" $args
