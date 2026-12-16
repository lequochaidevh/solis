#!/usr/bin/env bash
set -euo pipefail

# Resolve the base simulation directory where this script, asset/, and hw-sim-build/ reside
SIM_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$SIM_DIR/hw-sim-build"
RENODE_DIR="$BUILD_DIR/renode-portable"
RENODE_BIN="$RENODE_DIR/renode"
SRC_ASSET_DIR="$SIM_DIR/asset"
DST_ASSET_DIR="$BUILD_DIR/asset"

# Download configuration for Renode Linux Portable
DOWNLOAD_HOST="builds.renode.io"
ARCHIVE_NAME="renode-latest.linux-portable.tar.gz"

usage() {
    echo "Usage: $0 <scenario_name>"
    echo ""
    echo "Examples:"
    echo "  $0 uart_pty"
    echo "  $0 uart_pty.resc"
    if [[ -d "$SRC_ASSET_DIR" ]]; then
        echo ""
        echo "Available scenarios in asset/:"
        find "$SRC_ASSET_DIR" -maxdepth 2 -name "*.resc" -printf "  - %f\n" 2>/dev/null || true
    fi
    exit 1
}

# 1. Validate CLI arguments
if [[ $# -lt 1 ]]; then
    usage
fi

SCENARIO_INPUT="$1"
SCENARIO_NAME="${SCENARIO_INPUT%.resc}"
SCENARIO_FILE="${SCENARIO_NAME}.resc"

# 2. Check and bootstrap Renode Portable into hw-sim-build/ if missing
if [[ ! -x "$RENODE_BIN" ]]; then
    echo "[SOLIS-SIM] Renode not found in $RENODE_DIR. Downloading..."
    mkdir -p "$RENODE_DIR"
    cd "$RENODE_DIR"

    wget -q --show-progress "https://${DOWNLOAD_HOST}/${ARCHIVE_NAME}" -O "$ARCHIVE_NAME"
    echo "[SOLIS-SIM] Extracting Renode Portable..."
    tar xf "$ARCHIVE_NAME" --strip-components=1
    rm -f "$ARCHIVE_NAME"
    echo "[SOLIS-SIM] Renode installed successfully."
fi

# 3. Sync scenarios from asset/ to hw-sim-build/asset/
if [[ ! -d "$SRC_ASSET_DIR" ]]; then
    echo "[ERROR] Source asset directory not found: $SRC_ASSET_DIR"
    exit 1
fi

mkdir -p "$DST_ASSET_DIR"
cp -rf "$SRC_ASSET_DIR/." "$DST_ASSET_DIR/"

TARGET_RESC="$DST_ASSET_DIR/$SCENARIO_FILE"
if [[ ! -f "$TARGET_RESC" ]]; then
    echo "[ERROR] Scenario file not found: $TARGET_RESC"
    usage
fi

# 4. Launch Renode from its portable root so built-in @scripts/ and @platforms/ resolve properly
echo "[SOLIS-SIM] Launching scenario: $SCENARIO_FILE"
cd "$RENODE_DIR"
exec ./renode --console --disable-gui "$TARGET_RESC"
