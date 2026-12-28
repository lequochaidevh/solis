## Zero-Copy & Copy-on-Write (CoW) Multi-Branch Pipeline

This architecture illustrates how SOLIS transports strongly typed binary C++ structs (`sensor.imu`, `sensor.pose`) across asynchronous multi-threaded branches (`router`, `tee`, `queue`) with **zero-copy by default** and **automatic Copy-on-Write isolation** on mutation.

```mermaid
flowchart TD
    SRC["<b>SensorRigSrc</b><br/>Emits immutable binary structs"]

    RTR{"<b>Topic Router</b><br/>routes: sensor.imu / sensor.pose"}

    Q_POSE["<b>Queue (Pose)</b><br/>Worker Thread"]
    S_NAV(["<b>NavEstimatorSink</b><br/>Read-only PoseData (0-copy)"])

    TEE["<b>Tee</b><br/>Shares immutable PacketPtr (use_count = 2)"]

    Q_RAW["<b>Queue (Raw)</b><br/>Worker Thread"]
    S_RAW(["<b>RawLoggerSink</b><br/>Read-only ImuData (calibrated=NO, 0-copy)"])

    Q_CAL["<b>Queue (Calib)</b><br/>Worker Thread"]
    CAL["<b>ImuCalibrator</b><br/>pkt-&gt;get&lt;ImuData&gt;() + Packet::make&lt;ImuData&gt;()"]
    S_CTRL(["<b>CtrlLoopSink</b><br/>Calibrated ImuData (calibrated=YES)"])

    SRC -- "(*data, type)" --> RTR
    RTR -- "sensor.pose (src_1)" --> Q_POSE
    Q_POSE -- "Zero-copy ref" --> S_NAV

    RTR -- "sensor.imu (src_0)" --> TEE
    TEE -- "Shared ref 1" --> Q_RAW
    TEE -- "Shared ref 2" --> Q_CAL

    Q_RAW -- "const ImuData*" --> S_RAW
    Q_CAL -- "const ImuData*" --> CAL
    CAL -- "New Packet (calibrated=YES)" --> S_CTRL
```

### Key Architectural Mechanisms

1. **Topic-Based Routing (`RouterElement`):** Incoming packets are demultiplexed by their `TypeDescriptor` (`sensor.imu` $\rightarrow$ `src_0`, `sensor.pose` $\rightarrow$ `src_1`) without inspecting or deserializing the underlying struct payload.
2. **Zero-Copy Fan-Out (`Tee` + `Queue`):** `Tee` forwards `const PacketPtr&` across branches. Downstream `Queue` elements store `PacketPtr` in their worker queues, incrementing `std::shared_ptr` atomic reference counts without duplicating payload memory.
