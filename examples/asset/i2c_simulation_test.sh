#!/bin/bash

# Default I2C Device Address (BUS will be auto-detected or safely created)
BUS=8
ADDR=0x48
AUTO_MODE=false

# Parse command-line arguments
if [[ "$1" == "--auto" || "$1" == "-a" ]]; then
    AUTO_MODE=true
    echo ">>> RUNNING IN AUTO MODE (2s delay per step) <<<"
fi

echo "=== 1. CHECKING I2C-TOOLS ==="
if ! command -v i2cset &> /dev/null || ! command -v i2cdump &> /dev/null || ! command -v i2cdetect &> /dev/null; then
    read -p "'i2c-tools' is not installed. Do you want to install it now? (y/n): " choice
    case "$choice" in 
        y|Y )
            echo "Updating and installing i2c-tools..."
            sudo apt-get update && sudo apt-get install -y i2c-tools
            if [ $? -ne 0 ]; then
                echo "Error installing i2c-tools. Please check your network or sudo permissions."
                exit 1
            fi
            ;;
        * )
            echo "Aborting script due to missing i2c-tools."
            exit 1
            ;;
    esac
else
    echo "-> i2c-tools is already installed."
fi

echo -e "\n=== 2. SAFETY CHECK & LOADING KERNEL MODULES ==="
sudo modprobe i2c-dev

# Check if an i2c-stub bus is ALREADY loaded on the system
EXISTING_STUB=$(sudo i2cdetect -l | grep -i "stub" | awk '{print $1}' | sed 's/i2c-//' | head -n 1)

if [ -n "$EXISTING_STUB" ]; then
    BUS=$EXISTING_STUB
    echo "-> Found active simulated bus: /dev/i2c-$BUS (SMBus stub driver). Safe to proceed."
else
    # No stub exists yet: find the exact next free bus number Linux will assign
    NEXT_FREE_BUS=0
    while [ -e "/dev/i2c-$NEXT_FREE_BUS" ]; do
        ((NEXT_FREE_BUS++))
    done

    # Check if user configured a real hardware bus by mistake
    if [ -e "/dev/i2c-$BUS" ]; then
        BUS_NAME=$(cat /sys/class/i2c-dev/i2c-$BUS/name 2>/dev/null)
        echo "DANGER: /dev/i2c-$BUS is used by REAL hardware ('$BUS_NAME'), NOT a simulated bus!"
        echo "Aborting modprobe to protect your hardware."
        echo "-> TIP: Please update 'BUS=$NEXT_FREE_BUS' in this script and run again."
        exit 1
    fi

    if [ "$BUS" -ne "$NEXT_FREE_BUS" ]; then
        echo "WARNING: /dev/i2c-$BUS does not exist, and Linux will assign /dev/i2c-$NEXT_FREE_BUS next."
        echo "-> TIP: Please update 'BUS=$NEXT_FREE_BUS' in this script so it matches. Aborting modprobe."
        exit 1
    fi

    echo "-> Safe to probe. Loading i2c-stub on /dev/i2c-$BUS..."
    sudo modprobe i2c-stub chip_addr=$ADDR
    if [ $? -ne 0 ] || [ ! -e "/dev/i2c-$BUS" ]; then
        echo "ERROR: Failed to load i2c-stub on /dev/i2c-$BUS."
        exit 1
    fi
    echo "-> Successfully created simulated bus /dev/i2c-$BUS."
fi

# Grant read/write permissions to all users on the simulated I2C bus
echo "-> Setting permissions (chmod 666) on /dev/i2c-$BUS..."
sudo chmod 666 /dev/i2c-$BUS

echo -e "\n=== 3. RUNNING TEST SCENARIOS (BUS=$BUS, ADDR=$ADDR) ==="

# --- STEP 1: SET TEMP = 50 ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 1] Auto-running in 2s..."
    sleep 2
    step1_choice="y"
else
    read -p "[Step 1] Set temp = 50 (0x0032 > 45)? (y/n): " step1_choice
fi

if [[ "$step1_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 1..."
    i2cset -y $BUS $ADDR 0x00 0x0032 w
    sleep 0.2
    i2cdump -y $BUS $ADDR
else
    echo "-> Skipping Step 1."
fi

echo ""

# --- STEP 2: SET STATUS = 1 ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 2] Auto-running in 2s..."
    sleep 2
    step2_choice="y"
else
    read -p "[Step 2] Set status = 1 (0x05 = 0x01) -> Trigger writing data to row 10? (y/n): " step2_choice
fi

if [[ "$step2_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 2..."
    i2cset -y $BUS $ADDR 0x05 0x01 b
    sleep 0.2
    i2cdump -y $BUS $ADDR
else
    echo "-> Skipping Step 2."
fi

echo ""

# --- STEP 3: DECREASE TEMP = 40 ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 3] Auto-running in 2s..."
    sleep 2
    step3_choice="y"
else
    read -p "[Step 3] Decrease temp = 40 (0x0028 <= 42) -> Auto-clear row 10? (y/n): " step3_choice
fi

if [[ "$step3_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 3..."
    i2cset -y $BUS $ADDR 0x00 0x0028 w
    sleep 0.2
    i2cdump -y $BUS $ADDR
else
    echo "-> Skipping Step 3."
fi

echo -e "\n=== 4. CLEANING REGISTERS ==="
if [ "$AUTO_MODE" = true ]; then
    echo "[Clean] Auto-cleaning registers in 2s..."
    sleep 2
    clean_choice="y"
else
    read -p "Do you want to reset all registers back to 0x00? (y/n): " clean_choice
fi

if [[ "$clean_choice" =~ ^[Yy]$ ]]; then
    echo "Clearing registers from 0x00 to 0x1f..."
    # Clear the first 32 bytes (covers both row 00 and row 10). Change to {0..255} to wipe all 256 bytes
    for i in {0..31}; do
        i2cset -y $BUS $ADDR $i 0x00 b 2>/dev/null
    done
    echo "-> Dump result after cleaning:"
    i2cdump -y $BUS $ADDR
else
    echo "-> Skipping cleanup step."
fi

echo -e "\n=== 5. UNLOADING KERNEL MODULE (RMMOD) ==="
if [ "$AUTO_MODE" = true ]; then
    echo "[Unload] Auto-unloading i2c-stub in 2s..."
    sleep 2
    rmmod_choice="y"
else
    read -p "Do you want to unload 'i2c-stub' module (sudo rmmod i2c-stub)? (y/n): " rmmod_choice
fi

if [[ "$rmmod_choice" =~ ^[Yy]$ ]]; then
    echo "Unloading i2c-stub..."
    sudo rmmod i2c-stub
    if [ $? -eq 0 ]; then
        echo "-> Successfully unloaded i2c-stub (/dev/i2c-$BUS removed)."
    else
        echo "ERROR: Failed to unload i2c-stub (make sure no program is currently holding /dev/i2c-$BUS open)."
    fi
else
    echo "-> Keeping i2c-stub loaded on /dev/i2c-$BUS."
fi
