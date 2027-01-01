#pragma once
#include "packet.hpp"
#include <functional>
#include <memory>
#include <string>
#include <cstdint>
#include <mutex>
#include <vector>

namespace solis {

class Element;
class SinkPad;

class Pad {
 public:
    enum class Direction { SRC, SINK };
    enum class CallbackReturnState {
        Continue,         // Pass data through and keep this probe active
        DropData,         // Drop the current data/packet (pipeline drop) and keep probe active
        RemoveProbe,      // Pass data through and auto-unregister this probe (one-shot)
        DropAndRemove,    // Drop the current data/packet and auto-unregister this probe
        BreakProbeChain,  // Pass data through, keep probe active, but skip remaining probes in the chain
        DataError,        // Current data is corrupted/invalid; drop data and trigger error handling/logging
    };
    using ProbeCallback = std::function<CallbackReturnState(const PacketPtr&)>;
    Pad(std::string name, Direction dir, TypeDescriptor caps, Element* parent)
        : _name(std::move(name)), _direction(dir), _caps(std::move(caps)), _parent(parent) {}
    virtual ~Pad() = default;
    const std::string&    name() const;
    const TypeDescriptor& caps() const;
    Element*              parent() const;
    uint64_t              add_probe(ProbeCallback cb);  // return ID
    void                  remove_probe(uint64_t probe_id);
    CallbackReturnState   run_probes(const PacketPtr& packet);

 protected:
    std::string    _name;
    Direction      _direction;
    TypeDescriptor _caps;
    Element*       _parent{nullptr};

 private:
    struct ProbeEntry {
        uint64_t      id;
        ProbeCallback cb;
    };

    std::mutex              _probe_mutex;
    uint64_t                _next_probe_id{1};
    std::vector<ProbeEntry> _probes;
};

class SinkPad : public Pad {
 public:
    using ChainCallback = std::function<void(const PacketPtr&)>;
    SinkPad(std::string name, TypeDescriptor caps, Element* parent, ChainCallback cb)
        : Pad(std::move(name), Direction::SINK, std::move(caps), parent), _chain_cb(std::move(cb)) {}

    void receive(const PacketPtr& packet);

 private:
    ChainCallback _chain_cb;
};

class SrcPad : public Pad {
 public:
    SrcPad(std::string name, TypeDescriptor caps, Element* parent)
        : Pad(std::move(name), Direction::SRC, std::move(caps), parent) {}
    Result link(const std::shared_ptr<SinkPad>& sink);
    void   push(const PacketPtr& packet);
    bool   is_linked() const;

    std::shared_ptr<SinkPad> peer() const;

 private:
    std::weak_ptr<SinkPad> _peer;
};

}  // namespace solis