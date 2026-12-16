# Hardware-in-the-Loop (HIL) Simulation with Renode

> **Virtual Microcontroller & Peripheral Simulation for SOLIS Pipelines**  
> *Maintained by the SOLIS Core Team*

This guide explains how to simulate embedded hardware (MCUs, UART, I2C, SPI, and CAN buses) in user-space using [Renode](https://renode.io) without requiring physical development boards or modifying the host Linux kernel.

---

## Architecture Overview

Renode emulates full embedded boards (such as STM32F4, nRF52840, and RISC-V) and exposes virtual hardware interfaces directly to SOLIS elements:

```text
+-----------------------------------+       PTY Bridge        +----------------------------------+
|         Renode Simulator          |     (/tmp/ttyV0)        |          SOLIS Pipeline          |
|                                   |                         |                                  |
|  [STM32F4 MCU] ---> [UART4 TX/RX] |========================>| [serialsrc] ---> [consolesink]   |
|        |                          |                         |                                  |
|   [I2C / SPI / CAN Peripherals]   |                         |                                  |
+-----------------------------------+                         +----------------------------------+
