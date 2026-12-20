## `serialsrc`

> **Asio-backed UART, USB-CDC, and raw character device byte stream source**  
> *Maintained by the SOLIS Core Team*

### Framing Modes Comparison

| Criteria | `framing=raw` | `framing=fixed` | `framing=delimiter` |
| :--- | :--- | :--- | :--- |
| **Packetization** | Immediately wraps whatever bytes are read from the kernel (`1..max-bytes`) into a packet. | Waits until an exact `frame-size` number of bytes is accumulated before creating a packet. | Accumulates bytes until a specific `delimiter` byte (e.g., `0x0A`, `0x00`) is encountered. |
| **Latency** | Lowest (zero buffering delay). | Depends on the transmission time required to receive `frame-size` bytes. | Depends on the transmission time required to complete a message. |
| **Frame Slippage Risk** | None (no concept of frame boundaries; may split a message mid-stream). | High if a single byte is dropped on the line (shifts alignment for all subsequent packets). | Low (noise or byte loss corrupts only the current packet; auto-resyncs on the next delimiter). |
| **Parameters** | `max-bytes` | `frame-size` | `delimiter`, `max-bytes` |

---

### When to Use Each Mode

#### 1. Use `framing=raw` when:
* **Ultra-low latency bridging:** You need to forward raw data streams with minimal delay (e.g., `serialsrc ! udpsink` to pipe serial traffic directly over the network).
* **Dynamic-length protocols:** The device protocol uses variable-length frames defined by a header field (such as MAVLink or Modbus RTU) that will be decoded by a dedicated downstream parser element.

#### 2. Use `framing=fixed` when:
* **Fixed-size binary payloads:** Hardware devices (such as IMUs, ADCs, or encoders) output binary structs of a strictly constant size (e.g., every sample is exactly `frame-size=32` bytes) at a steady rate over a reliable link.

#### 3. Use `framing=delimiter` when:
* **Line-based text protocols:** The device sends ASCII strings, JSON objects, or NMEA GPS sentences terminated by a newline character (`delimiter=0x0A` / `\n`).
* **Self-synchronizing binary protocols:** The protocol uses end-of-frame marker bytes—such as COBS (`delimiter=0x00`) or SLIP (`delimiter=0xC0`)—allowing the stream to automatically recover synchronization after line noise.

```sh
# Terminal 1 - (Host) -> simulation (STM32F4_Discovery)
./external/simulation/build_elf.sh ./external/simulation/asset/duplex_fw.c
./external/simulation/rennode-launch.sh duplex_fw

# Terminal 2 - in build/ (Host)
SOLIS_LOG_LEVEL=info ./tools/solis-launch --stats=1000 \
    serialsrc device=/tmp/ttyV0 baudrate=115200 location=./examples/uart_src.json ! \
    tee name=branch_a ! \
    rulemap location=./examples/temperature_control.json ! \
    serialsink device=/tmp/ttyV0 baudrate=115200 location=./examples/uart_sink.json \
    branch_a. ! queue ! consolesink type=text

# Terminal 3 - test overhead
(HOST) printf "SET=855\r\n" > /tmp/ttyV0
```

### `i2csrc` `spisrc` test

### `fields` Configuration in JSON (src)
| Field | Type | Description |
| :--- | :--- | :--- |
| `name` | `string` | Identifier name of the register or data entry to read |
| `reg` | `string` | Register address as a hex string (e.g., `"80"`). **Note:** `"00"` means write in some slaves |
| `len` | `number` | Number of bytes to read or write |
| `format` | `string` | Data format (e.g., `"u16"`, `"i16"`, `"f32"`) |

```sh
# Terminal 1 - (Host) -> in ${PROJECT} simulation (script)
./examples/asset/i2c_simulation_test.sh

# Terminal 2 - in ${PROJECT}/build/ (Host)
SOLIS_LOG_LEVEL=info ./tools/solis-launch --stats=1000 \
    i2csrc device=/dev/i2c-8 location=./examples/i2c_src.json ! \
    rulemap location=./examples/iohw_control.json ! \
    i2csink device=/dev/i2c-8 location=./examples/i2c_sink.json

# Terminal 1 - (Host) -> in ${PROJECT} simulation (script)
./examples/asset/spi_simulation_test.sh
```

```sh
SOLIS_LOG_LEVEL=info ./tools/solis-launch --stats=1000 \
    spisrc device=/dev/spidev0 location=./examples/spi_src.json ! \
    rulemap location=./examples/iohw_control.json ! \
    spisink device=/dev/spidev0 location=./examples/spi_sink.json

```
