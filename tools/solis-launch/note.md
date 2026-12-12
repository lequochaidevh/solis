# Debug With Bus

### Fast Log with Flush:
```cpp
    // Push Watch: prints log immediately on the posting thread with zero queue latency
    auto watch_id = bus->add_watch(
        [](const solis::MessagePtr& msg) -> bool {
            if (!msg) return true;
            print_bus_message(*msg);
            if (msg->type == solis::MessageType::ERROR || msg->type == solis::MessageType::EOS) {
                g_quit = true;
                return false;  // Unregister watch once terminal ERROR/EOS is received
            }
            return true;  // Keep watch active
        },
        solis::MessageType::ANY);

    while (!g_quit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    bus->remove_watch(watch_id);
```

### Low because non flush
```cpp
    while (!g_quit) {
        // Pop ANY so disabled INFO/STATE messages don't pile up in Bus memory
        auto msg = bus->timed_pop(std::chrono::milliseconds(50), MessageType::ANY);
        if (!msg) continue;

        print_bus_message(*msg);

        if (msg->type == MessageType::ERROR || msg->type == MessageType::EOS) {
            break;
        }
    }
```
