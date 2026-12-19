#!/bin/bash

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="/tmp/spi_stub"
AUTO_MODE=false

# Parse command-line arguments
if [[ "$1" == "--auto" || "$1" == "-a" ]]; then
    AUTO_MODE=true
    echo ">>> RUNNING IN AUTO MODE (2s delay per step) <<<"
fi

echo "=== 1. CHECKING BUILD TOOLS & HEADERS ==="
if [ ! -d "/lib/modules/$(uname -r)/build" ]; then
    read -p "Linux kernel headers are missing. Do you want to install them now? (y/n): " choice
    case "$choice" in 
        y|Y )
            sudo apt-get update && sudo apt-get install -y build-essential linux-headers-$(uname -r)
            if [ $? -ne 0 ]; then
                echo "ERROR: Failed to install kernel headers."
                exit 1
            fi
            ;;
        * )
            echo "Aborting script due to missing kernel headers."
            exit 1
            ;;
    esac
else
    echo "-> Kernel headers are already installed."
fi

echo -e "\n=== 2. COMPILING SPI_STUB KERNEL MODULE ==="
mkdir -p "$BUILD_DIR"

if [ ! -f "$SCRIPT_DIR/spi_stub.c" ]; then
    echo "ERROR: Cannot find spi_stub.c in $SCRIPT_DIR"
    exit 1
fi

cp "$SCRIPT_DIR/spi_stub.c" "$BUILD_DIR/"
if [ -f "$SCRIPT_DIR/Makefile" ]; then
    cp "$SCRIPT_DIR/Makefile" "$BUILD_DIR/"
else
    echo "obj-m += spi_stub.o" > "$BUILD_DIR/Makefile"
fi

make -C /lib/modules/$(uname -r)/build M="$BUILD_DIR" clean > /dev/null
make -C /lib/modules/$(uname -r)/build M="$BUILD_DIR" modules > /dev/null
if [ $? -ne 0 ] || [ ! -f "$BUILD_DIR/spi_stub.ko" ]; then
    echo "ERROR: Failed to compile spi_stub.ko!"
    exit 1
fi
echo "-> Successfully compiled spi_stub.ko."

echo -e "\n=== 3. LOADING KERNEL MODULES & BINDING MULTI-CS SPIDEV ==="
sudo modprobe spidev

# Helper function to unbind all spi-stub child devices
unbind_all_stub_devs() {
    for dev_path in /sys/bus/spi/devices/*; do
        if readlink -f "$dev_path" 2>/dev/null | grep -q "spi-stub"; then
            DEV_NAME=$(basename "$dev_path")
            if [ -e "$dev_path/driver" ]; then
                echo "$DEV_NAME" | sudo tee /sys/bus/spi/drivers/spidev/unbind > /dev/null 2>&1
            fi
        fi
    done
}

# Unbind and unload existing spi_stub if already active
if lsmod | grep -q "^spi_stub"; then
    echo "-> Reloading existing spi_stub module..."
    unbind_all_stub_devs
    sudo rmmod spi_stub
fi

sudo insmod "$BUILD_DIR/spi_stub.ko"
if [ $? -ne 0 ]; then
    echo "ERROR: Failed to insmod spi_stub.ko! Check 'dmesg | tail -n 10'."
    exit 1
fi
sleep 0.2

# Bind spidev driver and set permissions (666) for all CS devices under spi-stub
SPIDEV_NODES=()
for dev_path in /sys/bus/spi/devices/*; do
    if readlink -f "$dev_path" 2>/dev/null | grep -q "spi-stub"; then
        DEV_NAME=$(basename "$dev_path")
        if [ ! -e "$dev_path/driver" ]; then
            echo "spidev" | sudo tee "$dev_path/driver_override" > /dev/null
            echo "$DEV_NAME" | sudo tee /sys/bus/spi/drivers/spidev/bind > /dev/null
        fi
        NODE="/dev/spidev${DEV_NAME#spi}"
        if [ -e "$NODE" ]; then
            sudo chmod 666 "$NODE"
            SPIDEV_NODES+=("$NODE")
            echo "-> Ready: $NODE (chmod 666)"
        fi
    fi
done

REGS_CS0=$(find /sys/devices/platform/ -maxdepth 2 -name "regs_cs0" 2>/dev/null | grep "spi-stub" | head -n 1)
REGS_CS1=$(find /sys/devices/platform/ -maxdepth 2 -name "regs_cs1" 2>/dev/null | grep "spi-stub" | head -n 1)

if [ ${#SPIDEV_NODES[@]} -lt 2 ] || [ -z "$REGS_CS0" ] || [ -z "$REGS_CS1" ]; then
    echo "ERROR: Missing /dev/spidevX.0, /dev/spidevX.1, or sysfs regs_cs* files!"
    exit 1
fi

sudo chmod 666 "$REGS_CS0" "$REGS_CS1"
echo "-> RAM Regs CS0 Ready : $REGS_CS0 (chmod 666)"
echo "-> RAM Regs CS1 Ready : $REGS_CS1 (chmod 666)"

echo -e "\n=== 4. RUNNING MULTI-CS TEST SCENARIOS ==="

# --- STEP 1: CS0 SET TEMP = 50 (0x0032 > 45) ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 1 - CS0] Auto-running in 2s..."
    sleep 2
    step1_choice="y"
else
    read -p "[Step 1 - CS0] Set temp = 50 (0x00 = 0x32, 0x01 = 0x00) on CS0? (y/n): " step1_choice
fi

if [[ "$step1_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 1 on CS0..."
    echo "0x00 0x32" > "$REGS_CS0"
    echo "0x01 0x00" > "$REGS_CS0"
    sleep 0.2
    cat "$REGS_CS0"
else
    echo "-> Skipping Step 1."
fi

echo ""

# --- STEP 2: CS0 SET STATUS = 1 (0x05 = 0x01) ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 2 - CS0] Auto-running in 2s..."
    sleep 2
    step2_choice="y"
else
    read -p "[Step 2 - CS0] Set status = 1 (0x05 = 0x01) on CS0 -> Trigger row 10? (y/n): " step2_choice
fi

if [[ "$step2_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 2 on CS0..."
    echo "0x05 0x01" > "$REGS_CS0"
    sleep 0.2
    cat "$REGS_CS0"
else
    echo "-> Skipping Step 2."
fi

echo ""

# --- STEP 3: CS1 WRITE INDEPENDENT DATA (VERIFY ISOLATION) ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 3 - CS1] Auto-running in 2s..."
    sleep 2
    step3_choice="y"
else
    read -p "[Step 3 - CS1] Write test data (0x00 = 0xAA, 0x01 = 0xBB) on CS1? (y/n): " step3_choice
fi

if [[ "$step3_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 3 on CS1..."
    echo "0x00 0xAA" > "$REGS_CS1"
    echo "0x01 0xBB" > "$REGS_CS1"
    sleep 0.2
    cat "$REGS_CS1"
else
    echo "-> Skipping Step 3."
fi

echo ""

# --- STEP 4: CS0 DECREASE TEMP = 40 (0x0028 <= 42) ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 4 - CS0] Auto-running in 2s..."
    sleep 2
    step4_choice="y"
else
    read -p "[Step 4 - CS0] Decrease temp = 40 (0x00 = 0x28, 0x01 = 0x00) -> Auto-clear row 10? (y/n): " step4_choice
fi

if [[ "$step4_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 4 on CS0..."
    echo "0x00 0x28" > "$REGS_CS0"
    echo "0x01 0x00" > "$REGS_CS0"
    sleep 0.2
    cat "$REGS_CS0"
else
    echo "-> Skipping Step 4."
fi

echo -e "\n=== 5. CLEANING RAM REGISTERS (CS0 & CS1) ==="
if [ "$AUTO_MODE" = true ]; then
    echo "[Clean] Auto-cleaning RAM registers in 2s..."
    sleep 2
    clean_choice="y"
else
    read -p "Do you want to reset all RAM registers (CS0 & CS1) back to 0x00? (y/n): " clean_choice
fi

if [[ "$clean_choice" =~ ^[Yy]$ ]]; then
    echo "Clearing all 256 bytes in RAM for both CS0 and CS1..."
    echo "clean" > "$REGS_CS0"
    echo "clean" > "$REGS_CS1"
    echo "-> Dump result after cleaning:"
    cat "$REGS_CS0"
    cat "$REGS_CS1"
else
    echo "-> Skipping cleanup step."
fi

echo -e "\n=== 6. UNBINDING & UNLOADING KERNEL MODULE (RMMOD) ==="
if [ "$AUTO_MODE" = true ]; then
    echo "[Unload] Auto-unloading spi_stub in 2s..."
    sleep 2
    rmmod_choice="y"
else
    read -p "Do you want to unbind all spidev nodes and unload 'spi_stub' module? (y/n): " rmmod_choice
fi

if [[ "$rmmod_choice" =~ ^[Yy]$ ]]; then
    echo "Unbinding all simulated devices and unloading spi_stub..."
    unbind_all_stub_devs
    sudo rmmod spi_stub
    if [ $? -eq 0 ]; then
        echo "-> Successfully unloaded spi_stub (all /dev/spidevX.Y nodes removed)."
    else
        echo "ERROR: Failed to unload spi_stub (make sure no program is holding /dev/spidevX.Y open)."
    fi
else
    echo "-> Keeping spi_stub loaded (${SPIDEV_NODES[*]} and regs_cs* remain active)."
fi
