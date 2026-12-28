# Zero-Copy File Descriptor & Unix Domain Socket IPC Plugins

This module provides four GStreamer-inspired SOLIS elements for zero-copy OS file descriptor (`solis::SharedFd`) acquisition, consumption, and cross-process transfer via Linux `SCM_RIGHTS` over Unix Domain Sockets (`AF_UNIX`).

---

## 1. Overview & Architecture

Instead of copying large payloads (camera frames, DMA-BUF handles, tensors, or files) across user space and sockets, these plugins pass lightweight RAII `solis::SharedFd` wrappers (`std::shared_ptr<solis::SharedFd>`):

```text
Process A (Producer)                                        Process B (Consumer)
┌────────────────┐     ┌────────────────────┐                 ┌────────────────────┐     ┌─────────────────┐
│ sharedfdsrc    │────▶│ usockfdsink        │══(SCM_RIGHTS)══▶│ usockfdsrc         │────▶│ universalfdsink │
│ (open path->fd)│     │ (AF_UNIX server)   │  48B header     │ (AF_UNIX client)   │     │ (pread -> out)  │
└────────────────┘     └────────────────────┘  + raw FD       └────────────────────┘     └─────────────────┘
```

### Key Features

* **RAII Lifecycle Management (`solis::SharedFd`)**: Automatically calls `close(fd)` only when the last `Packet` reference across all `tee` / `router` branches is destroyed.
* **Zero Payload Bytes Over Socket**: `usockfdsink` transmits a fixed control header (`SolisUnixFdMsg`) alongside the kernel file descriptor via `sendmsg` + `SCM_RIGHTS`.
* **Non-Destructive Multi-Branch Reads**: `universalfdsink` uses `pread(..., offset=0)` so multiple parallel downstream branches can inspect the same file descriptor without mutating the kernel file offset.
* **Auto-Reconnect Receiver**: `usockfdsrc` automatically retries connecting to `location` until the producer socket becomes available.

---

## 2. Plugin Reference

### 2.1 `sharedfdsrc` (`plugins/core-elements/sharedfdsrc.cpp`)

Opens any Linux filesystem or device path (`/etc/...`, `/tmp/...`, `/dev/video0`, `/dev/dma_heap/...`) and emits `ipc.fd` packets containing `solis::SharedFd`.

| Property | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `location` | `string` | `""` | **(Required)** File or device path to open. |
| `mode` | `string` | `"ro"` | Open mode: `"ro"` (`O_RDONLY`), `"rw"` (`O_RDWR`), `"wo"` (`O_WRONLY`). |
| `interval-ms` | `int` | `1000` | Interval in milliseconds between re-opens when `loop=true`. |
| `loop` | `bool` | `false` | Continuously re-open and push the file descriptor downstream. |

---

### 2.2 `universalfdsink` (`plugins/core-elements/universalfdsink.cpp`)

Reads bytes from incoming `solis::SharedFd` packets via `pread()` and writes them either to `stdout` or a target file.

| Property | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `location` | `string` | `""` | Destination file path. Prints to `stdout` when left empty. |
| `max-bytes` | `int` | `4096` | Maximum number of bytes to read per incoming file descriptor. |

---

### 2.3 `usockfdsink` (`plugins/io-unix/usockfdsink.cpp`)

Binds a `SOCK_SEQPACKET` Unix Domain Socket server and transfers incoming `solis::SharedFd` (or raw `int` FD) packets to a connected peer via `SCM_RIGHTS`.

| Property | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `location` | `string` | `""` | **(Required)** Filesystem path for the Unix Domain Socket (e.g., `/tmp/cam0.sock`). |

---

### 2.4 `usockfdsrc` (`plugins/io-unix/usockfdsrc.cpp`)

Connects to a `usockfdsink` Unix Domain Socket, receives file descriptors via `SCM_RIGHTS`, wraps them in `solis::SharedFd`, and pushes them downstream.

| Property | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `location` | `string` | `""` | **(Required)** Filesystem path of the target Unix Domain Socket. |

---

## 3. Quick Start & CLI Examples (`solis-launch`)

### Inspect Plugin Metadata

```bash
./tools/solis-inspect sharedfdsrc
./tools/solis-inspect sharedfdconv
./tools/solis-inspect usockfdsink
./tools/solis-inspect usockfdsrc
```

---

## 4. C++ Producer / Consumer Integration

Custom C++ elements (e.g., V4L2 camera capture or GPU/NPU inference) can produce and consume `solis::SharedFd` directly:

```cpp
#include "packet.hpp"
#include "shared_fd.hpp"

// Producer: wrap an existing DMA-BUF / memfd handle
auto sfd = std::make_shared<solis::SharedFd>(dmabuf_fd, frame_byte_size);
auto pkt = solis::Packet::make<solis::SharedFd>(std::move(sfd), "video.dmabuf");
src_pad->push(pkt);

// Consumer: access the underlying OS file descriptor
if (auto rx_fd = pkt->get<solis::SharedFd>()) {
    // Use rx_fd->fd with mmap(), Vulkan/OpenGL import, or pread()
}
```

## CLI TESTING

**Terminal 1**
```sh
./external/simulation/rennode-launch.sh duplex_fw
```

**Terminal 2**
```sh
SOLIS_LOG_LEVEL=info ./tools/solis-launch --stats=1000 \
  serialsrc device=/tmp/ttyV0 baudrate=115200 location=./examples/uart_src.json ! \
  tee name=branch_a \
  branch_a. ! queue ! rulemap location=./examples/temperature_control.json ! \
  serialsink device=/tmp/ttyV0 baudrate=115200 location=./examples/uart_sink.json \
  branch_a. ! queue ! sharedfdconv ! usockfdsink socket-path=/tmp/solis_serial_sfd.sock
```

**Terminal 3**
```sh
./tools/solis-launch --stats=1000 \
  usockfdsrc socket-path=/tmp/solis_serial_sfd.sock ! sharedfdconv type=text/plain ! consolesink
```

**Terminal 4**
```sh
printf "SET=855\r\n" > /tmp/ttyV0
```
