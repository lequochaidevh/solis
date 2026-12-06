# SOLIS — Stream Oriented Linked Intelligent System

> **A lightweight, C++17 plugin-based data streaming framework designed for generic `(*data, type)` pipelines.**

Inspired by GStreamer's modular architecture, **SOLIS** decouples data transport from data semantics. Instead of restricting pipelines to audio or video frames, SOLIS routes arbitrary payloads paired with type metadata across dynamically linked processing nodes—making it ideal for robotics, IoT, edge AI, and custom telemetry systems.

---

## 1. Problem Statement & Core Philosophy

Existing pipeline frameworks excel at multimedia processing but introduce heavy overhead and rigid media-centric abstractions when applied to general-purpose systems. Developers building robotics or heterogeneous data pipelines often end up reinventing thread management, buffering, and plugin loading from scratch.

**SOLIS solves this by providing:**
* **Type-Agnostic Payloads (`*data, type`):** Data flows through the system as an opaque pointer (`void*` or `std::shared_ptr<void>`) paired with a type descriptor (`TypeID` / MIME-like string), enabling zero-copy transmission of structs, tensors, JSON, or raw binary buffers.
* **Modular Plugin Architecture:** Core execution logic is completely decoupled from business logic. Processing units (`Elements`) are compiled as shared libraries (`.so` / `.dll` / `.dylib`) and loaded dynamically at runtime.
* **Dynamic Graph Linking:** Build linear pipelines or complex branching DAGs by linking `Source` and `Sink` pads with automatic type-compatibility negotiation.
* **Modern C++17 Core:** Built with RAII, smart pointers, move semantics, and minimal external dependencies for deterministic performance and memory safety.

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
  * Parses GStreamer-style pipeline description strings from the terminal (e.g., `solis-launch tcp-src port=8080 ! json-parser ! router ! console-sink`).
  * Instantiates elements, validates `type` compatibility across links, sets properties, and drives pipeline execution.

### Phase 3: Standard Plugin Ecosystem & SDK
Deliver a core set of built-in plugins and a clean C++17 SDK for third-party extensions.
* **Plugin ABI & Registry:** Macro-based plugin registration (`SOLIS_DEFINE_PLUGIN(...)`) for seamless runtime discovery via `dlopen` / `LoadLibrary`.
* **Core Plugins:**
  * *I/O Sources & Sinks:* `file-src`, `file-sink`, `tcp-src`, `udp-sink`, `console-sink`.
  * *Flow Control & Routing:* `tee` (stream splitter), `queue` (thread boundary & buffering), `type-router` (conditional routing based on `type`).
  * *Diagnostics:* `identity` (pass-through payload & latency inspector).

---

## 3. Project Structure

```text
solis/
├── CMakeLists.txt              # Root CMake build configuration (C++17)
├── include/
│   └── solis/
│       ├── core/               # Public headers (Packet, Element, Pad, Pipeline, Bus)
│       └── plugin/             # Plugin SDK & registration macros
├── src/
│   └── core/                   # Core framework implementation (libsolis)
├── tools/
│   ├── solis-launch/           # CLI pipeline parser & runner
│   └── solis-inspect/          # CLI plugin registry inspector
├── plugins/                    # Official built-in plugins (.so / .dll)
│   ├── core-elements/          # queue, tee, identity, type-router
│   └── io-net/                 # file, tcp, udp sources and sinks
├── examples/                   # Sample C++ applications & custom plugin templates
└── tests/                      # Unit and integration tests
```

---

## 4. Building from Source

### Prerequisites
* **Compiler:** C++17 compliant compiler (`GCC 8+`, `Clang 7+`, or `MSVC 2019+`)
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
./bin/solis-inspect type-router
```

### Running a Pipeline via CLI
```bash
./bin/solis-launch filesrc location=data.bin ! identity dump=true ! filesink location=out.bin
```

### C++17 API Example
```cpp
#include <solis/solis.hpp>

int main(int argc, char* argv[]) {
    solis::init(argc, argv);

    auto pipeline = solis::Pipeline::create("telemetry-pipeline");
    auto src      = solis::ElementFactory::make("tcp-src", "source");
    auto filter   = solis::ElementFactory::make("identity", "inspector");
    auto sink     = solis::ElementFactory::make("console-sink", "output");

    src->set_property("port", 9000);

    pipeline->add({src, filter, sink});
    solis::Element::link_many({src, filter, sink});

    pipeline->set_state(solis::State::PLAYING);
    pipeline->wait_for_eos(); // Wait until End-Of-Stream or interrupt
    pipeline->set_state(solis::State::NULL_STATE);

    return 0;
}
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
