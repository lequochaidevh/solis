# SOLIS — Stream Oriented Linked Intelligent System

> **A lightweight, C++17 plugin-based data streaming framework designed for generic `(*data, type)` pipelines.**

Inspired by GStreamer's modular architecture, **SOLIS** decouples data transport from data semantics. Instead of restricting pipelines to audio or video frames, SOLIS routes arbitrary payloads paired with type metadata across dynamically linked processing nodes—making it ideal for robotics, IoT, edge AI, and custom telemetry systems.

---

## 1. Problem Statement & Core Philosophy

Existing pipeline frameworks excel at multimedia processing but introduce heavy overhead and rigid media-centric abstractions when applied to general-purpose systems. Developers building robotics or heterogeneous data pipelines often end up reinventing thread management, buffering, and plugin loading from scratch.

**SOLIS solves this by providing:**
### 1.1 Overview & Coding Conventions
* **Language & Standard:** C++17 (GCC 9+), CMake 3.16+.
* **Naming & Style Conventions:**
  * **Classes / Structs:** `PascalCase` (e.g., `Router`, `TypeDescriptor`, `PluginManager`, `Bus`).
  * **Methods / Functions / Variables:** `snake_case` (e.g., `request_sink_pad()`, `parse_launch()`, `timed_pop()`).
  * **Private / Protected Class Members:** `_underscore_prefixed` (e.g., `_src_pads`, `_meta_chain`, `_pipeline_bus`, `_elements`).
  * **Code Comments:** English only in all source and header files.
  * **Memory & Safety:** Zero-copy payload transport (`std::shared_ptr<void>` + Copy-on-Write), RAII, strict encapsulation (`class` with private state), and runtime type-safe metadata (`std::type_index`).

---

## 2. Development Roadmap

### Phase 1: Core Engine & Base Data Structures
Establish the foundational runtime, memory lifecycle management, and graph execution model.
* **Packet / Buffer (`solis::Packet`):** Core data container encapsulating `std::shared_ptr<void> data`, `TypeDescriptor type`, timestamp, and metadata tags for safe, lock-free reference counting.
* **Element & Pad (`solis::Element`, `solis::Pad`):** Base interfaces for processing nodes (`Source`, `Transform`, `Sink`) and connection endpoints (`SrcPad`, `SinkPad`) with capability/type negotiation (`negotiate()`).
* **Pipeline & Bus (`solis::Pipeline`, `solis::Bus`):** State machine management (`NULL` → `READY` → `PAUSED` → `PLAYING`), asynchronous event/error messaging, and thread-safe queue scheduling.

### Phase 2: CLI Developer Tools (`solis-launch` & `solis-inspect`)
Provide command-line utilities to prototype, debug, and run pipelines without writing boilerplate C++ code.
* **`solis-inspect`:**
  * Scans plugin directories and loads shared libraries dynamically.
  * Outputs detailed metadata: plugin version, author, supported input/output `type` signatures, and configurable properties.
* **`solis-launch`:**
  * Parses GStreamer-style pipeline description strings from the terminal (e.g., `solis-launch tcp-src port=8080 ! json-parser ! router ! consolesink`).
  * Instantiates elements, validates `type` compatibility across links, sets properties, and drives pipeline execution.

### Phase 3: Standard Plugin Ecosystem & SDK
Deliver a core set of built-in plugins and a clean C++17 SDK for third-party extensions.
* **Plugin ABI & Registry:** Macro-based plugin registration (`SOLIS_DEFINE_PLUGIN(...)`) for seamless runtime discovery via `dlopen` / `LoadLibrary`.
* **Core Plugins:**
  * *I/O Sources & Sinks:* `file-src`, `file-sink`, `tcp-src`, `udp-sink`, `consolesink`.
  * *Flow Control & Routing:* `tee` (stream splitter), `queue` (thread boundary & buffering), `type-router` (conditional routing based on `type`).
  * *Diagnostics:* `identity` (pass-through payload & latency inspector).

---

## 3. Project Structure

```text
solis/
├── CMakeLists.txt              # Root CMake build configuration (C++17)
├── include/
│   └── core/                   # Public headers (Packet, Element, Pad, Pipeline, Bus)
├── src/
│   └── core/                   # Core framework implementation (libsolis)
├── tools/
│   ├── solis-launch/           # CLI pipeline parser & runner
│   └── solis-inspect/          # CLI plugin registry inspector
├── plugins/                    # Official built-in plugins (.so)
│   ├── core-elements/          # queue, tee, identity, type-router
│   └── io-net/                 # file, tcp, udp sources and sinks
├── examples/                   # Sample C++ applications & custom plugin templates
└── tests/                      # Unit and integration tests
```

---

## 4. Building from Source

### Prerequisites
* **Compiler:** C++17 compliant compiler (`GCC 9+`)
* **Build System:** `CMake 3.16+`

### Build Instructions
```bash
git clone https://github.com/lequochaidevh/solis.git
cd solis
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j\$(nproc)
```

---

## 5. Quick Start (Usage Preview)

### Inspecting Available Plugins
```bash
./bin/solis-inspect
./bin/solis-inspect router
```

### Running a Pipeline via CLI
```bash
./bin/solis-launch timersrc name=src interval_ms=400 message=FromUserApp ! queue ! identity ! consolesink
```

## 6. Debugger (Sample)
```mermaid
flowchart LR
    n0_serialsrc_0(["<b>serialsrc_0</b><br/>device=/tmp/ttyV0<br/>location=./examples/uart_src.json<br/>baudrate=115200"])
    n1_branch_a{{"<b>tee<br>branch_a</b>"}}
    n2_queue_2("<b>queue_2</b>")
    n3_rulemap_3("<b>rulemap_3</b><br/>location=./examples/temperature_control.json")
    n4_serialsink_4(["<b>serialsink_4</b><br/>device=/tmp/ttyV0<br/>location=./examples/uart_sink.json<br/>baudrate=115200"])
    n5_queue_5("<b>queue_5</b>")
    n6_consolesink_6(["<b>consolesink_6</b><br/>format=auto<br/>max-bytes=256"])

    n0_serialsrc_0 --> n1_branch_a
    n1_branch_a -->|"src_0"| n2_queue_2
    n1_branch_a -->|"src_1"| n5_queue_5
    n2_queue_2 --> n3_rulemap_3
    n3_rulemap_3 --> n4_serialsink_4
    n5_queue_5 --> n6_consolesink_6
```
```mermaid
flowchart LR
    n0_src_fast(["<b>timersrc<br>src_fast</b><br/>interval_ms=100<br/>message=FastSensor"])
    n1_r{{"<b>router<br>r</b><br/>config=./examples/router.conf"}}
    n2_src_slow(["<b>timersrc<br>src_slow</b><br/>interval_ms=300<br/>message=SlowSensor"])
    n3_queue_3("<b>queue_3</b>")
    n4_proc_a("<b>identity<br>proc_a</b>")
    n5_sink_a(["<b>consolesink<br>sink_a</b><br/>format=auto<br/>max-bytes=256"])
    n6_proc_b("<b>identity<br>proc_b</b>")
    n7_sink_b(["<b>consolesink<br>sink_b</b><br/>format=auto<br/>max-bytes=256"])

    n0_src_fast -->|"sink_0"| n1_r
    n1_r -->|"src_0"| n3_queue_3
    n1_r -->|"src_1"| n6_proc_b
    n2_src_slow -->|"sink_1"| n1_r
    n3_queue_3 --> n4_proc_a
    n4_proc_a --> n5_sink_a
    n6_proc_b --> n7_sink_b
```
---

## 6. License

Copyright 2026 Le Quoc Hai

Licensed under the **Apache License, Version 2.0** (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://apache.org

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
