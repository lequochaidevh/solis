#!/bin/bash

# Default I2C Device Addresses (BUS will be auto-detected or safely created)
BUS=8
ADDR_0=0x48
ADDR_1=0x49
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
    # Check if both 0x48 and 0x49 exist on the active stub bus; reload if 0x49 is missing
    if ! sudo i2cdetect -y $BUS | grep -q "49"; then
        echo "-> Active stub bus /dev/i2c-$BUS is missing $ADDR_1. Reloading i2c-stub with $ADDR_0,$ADDR_1..."
        sudo rmmod i2c-stub 2>/dev/null
        sudo modprobe i2c-stub chip_addr=$ADDR_0,$ADDR_1
        sleep 0.2
        BUS=$(sudo i2cdetect -l | grep -i "stub" | awk '{print $1}' | sed 's/i2c-//' | head -n 1)
    else
        echo "-> Found active simulated bus: /dev/i2c-$BUS with $ADDR_0 and $ADDR_1. Safe to proceed."
    fi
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

    echo "-> Safe to probe. Loading i2c-stub with $ADDR_0,$ADDR_1 on /dev/i2c-$BUS..."
    sudo modprobe i2c-stub chip_addr=$ADDR_0,$ADDR_1
    if [ $? -ne 0 ] || [ ! -e "/dev/i2c-$BUS" ]; then
        echo "ERROR: Failed to load i2c-stub on /dev/i2c-$BUS."
        exit 1
    fi
    echo "-> Successfully created simulated bus /dev/i2c-$BUS."
fi

# Grant read/write permissions (666) to all users on the simulated I2C bus
echo "-> Setting permissions (chmod 666) on /dev/i2c-$BUS..."
sudo chmod 666 /dev/i2c-$BUS

echo -e "\n=== 3. RUNNING TEST SCENARIOS (BUS=$BUS, ADDRS=$ADDR_0 & $ADDR_1) ==="

# --- STEP 1: SET TEMP = 50 ON 0x48 ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 1 - $ADDR_0] Auto-running in 2s..."
    sleep 2
    step1_choice="y"
else
    read -p "[Step 1 - $ADDR_0] Set temp = 50 (0x0032 > 45)? (y/n): " step1_choice
fi

if [[ "$step1_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 1 on $ADDR_0..."
    i2cset -y $BUS $ADDR_0 0x00 0x0032 w
    sleep 0.2
    i2cdump -y $BUS $ADDR_0
else
    echo "-> Skipping Step 1."
fi

echo ""

# --- STEP 2: SET STATUS = 1 ON 0x48 ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 2 - $ADDR_0] Auto-running in 2s..."
    sleep 2
    step2_choice="y"
else
    read -p "[Step 2 - $ADDR_0] Set status = 1 (0x05 = 0x01) -> Trigger writing data to row 10? (y/n): " step2_choice
fi

if [[ "$step2_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 2 on $ADDR_0..."
    i2cset -y $BUS $ADDR_0 0x05 0x01 b
    sleep 0.2
    i2cdump -y $BUS $ADDR_0
else
    echo "-> Skipping Step 2."
fi

echo ""

# --- STEP 3: WRITE 48042 (0xBBAA) TO REG 0x00 ON 0x49 ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 3 - $ADDR_1] Auto-running in 2s..."
    sleep 2
    step3_choice="y"
else
    read -p "[Step 3 - $ADDR_1] Write 48042 (0xBBAA) to reg 0x00 on $ADDR_1 (when: cs1_reg0 == 48042)? (y/n): " step3_choice
fi

if [[ "$step3_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 3 on $ADDR_1..."
    i2cset -y $BUS $ADDR_1 0x00 0xBBAA w
    sleep 0.2
    i2cdump -y $BUS $ADDR_1
else
    echo "-> Skipping Step 3."
fi

echo ""

# --- STEP 4: DECREASE TEMP = 40 ON 0x48 ---
if [ "$AUTO_MODE" = true ]; then
    echo "[Step 4 - $ADDR_0] Auto-running in 2s..."
    sleep 2
    step4_choice="y"
else
    read -p "[Step 4 - $ADDR_0] Decrease temp = 40 (0x0028 <= 42) -> Auto-clear row 10? (y/n): " step4_choice
fi

if [[ "$step4_choice" =~ ^[Yy]$ ]]; then
    echo "Running Step 4 on $ADDR_0..."
    i2cset -y $BUS $ADDR_0 0x00 0x0028 w
    sleep 0.2
    i2cdump -y $BUS $ADDR_0
else
    echo "-> Skipping Step 4."
fi

echo -e "\n=== 4. CLEANING REGISTERS ($ADDR_0 & $ADDR_1) ==="
if [ "$AUTO_MODE" = true ]; then
    echo "[Clean] Auto-cleaning registers in 2s..."
    sleep 2
    clean_choice="y"
else
    read -p "Do you want to reset registers on both $ADDR_0 and $ADDR_1 back to 0x00? (y/n): " clean_choice
fi

if [[ "$clean_choice" =~ ^[Yy]$ ]]; then
    echo "Clearing registers from 0x00 to 0x1f on $ADDR_0 and $ADDR_1..."
    for i in {0..31}; do
        i2cset -y $BUS $ADDR_0 $i 0x00 b 2>/dev/null
        i2cset -y $BUS $ADDR_1 $i 0x00 b 2>/dev/null
    done
    echo "-> Dump result after cleaning ($ADDR_0):"
    i2cdump -y $BUS $ADDR_0
    echo "-> Dump result after cleaning ($ADDR_1):"
    i2cdump -y $BUS $ADDR_1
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
