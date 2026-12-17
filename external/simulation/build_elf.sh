#!/usr/bin/env bash
set -euo pipefail

SIM_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$SIM_DIR/hw-sim-build"
SRC_ASSET_DIR="$SIM_DIR/asset"
DST_ASSET_DIR="$BUILD_DIR/asset"
DOCKERFILE_PATH="$SIM_DIR/docker/Dockerfile"

TOOLCHAIN_CACHE_DIR="$BUILD_DIR/toolchain"
TOOLCHAIN_TAR="$TOOLCHAIN_CACHE_DIR/solis-arm-gcc.tar"
TOOLCHAIN_IMAGE="solis-arm-gcc:latest"

usage() {
    echo "Usage: $0 [source_name.c]"
    exit 1
}

if [[ "${1:-}" == "-h" || "${1:-}" == "--help" ]]; then
    usage
fi

mkdir -p "$DST_ASSET_DIR" "$TOOLCHAIN_CACHE_DIR"

TARGET_FILE="${1:-}"
if [[ -n "$TARGET_FILE" ]]; then
    TARGET_FILE="$(basename "$TARGET_FILE")"
    if [[ ! -f "$SRC_ASSET_DIR/$TARGET_FILE" ]]; then
        echo "[ERROR] Firmware source file not found: $SRC_ASSET_DIR/$TARGET_FILE"
        exit 1
    fi
fi

# 1. Ensure toolchain Docker image is available (Daemon -> Local Tar Cache -> Build from Dockerfile)
if ! docker image inspect "$TOOLCHAIN_IMAGE" >/dev/null 2>&1; then
    if [[ -f "$TOOLCHAIN_TAR" ]]; then
        echo "[SOLIS-SIM] Loading cached toolchain image from $TOOLCHAIN_TAR..."
        docker load -i "$TOOLCHAIN_TAR" >/dev/null
    else
        echo "[SOLIS-SIM] Building toolchain image from $DOCKERFILE_PATH..."
        docker build -t "$TOOLCHAIN_IMAGE" -f "$DOCKERFILE_PATH" "$SIM_DIR"
        echo "[SOLIS-SIM] Caching image archive to $TOOLCHAIN_TAR..."
        docker save "$TOOLCHAIN_IMAGE" -o "$TOOLCHAIN_TAR"
    fi
fi

echo "[SOLIS-SIM] Compiling firmware ELF(s)..."

# 2. Compile firmware source files into ELF binaries
docker run --rm -i \
    -e TARGET_FILE="$TARGET_FILE" \
    -e HOST_UID="$(id -u)" \
    -e HOST_GID="$(id -g)" \
    -v "$SRC_ASSET_DIR:/src:ro" \
    -v "$DST_ASSET_DIR:/out" \
    "$TOOLCHAIN_IMAGE" \
    bash -s <<'EOF'
set -euo pipefail

cat <<'LDSCRIPT' > /tmp/stm32f4.ld
MEMORY
{
    FLASH (rx)  : ORIGIN = 0x08000000, LENGTH = 1024K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 128K
}
SECTIONS
{
    .text :
    {
        KEEP(*(.vectors))
        KEEP(*(.isr_vector))
        *(.text*)
        *(.rodata*)
    } > FLASH

    _sidata = LOADADDR(.data);
    .data :
    {
        _sdata = .;
        *(.data*)
        _edata = .;
    } > RAM AT > FLASH

    .bss :
    {
        _sbss = .;
        *(.bss*)
        _ebss = .;
    } > RAM
}
LDSCRIPT

shopt -s nullglob
if [[ -n "$TARGET_FILE" ]]; then
    files=("/src/$TARGET_FILE")
else
    files=(/src/*.c)
fi

if [[ ${#files[@]} -eq 0 ]]; then
    echo "[ERROR] No .c source files found in /src."
    exit 1
fi

for src in "${files[@]}"; do
    base=$(basename "${src%.c}")
    out_elf="/out/${base}.elf"
    echo "  -> Compiling ${base}.c => ${base}.elf"
    arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -O1 -Wall -Wextra \
        -nostdlib -T /tmp/stm32f4.ld "$src" -o "$out_elf"
done

chown -R "$HOST_UID:$HOST_GID" /out
EOF

echo "[SOLIS-SIM] Done."
