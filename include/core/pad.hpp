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
    using ProbeCallback = std::function<bool(const PacketPtr&)>;
    Pad(std::string name, Direction dir, TypeDescriptor caps, Element* parent)
        : _name(std::move(name)), _direction(dir), _caps(std::move(caps)), _parent(parent) {}
    virtual ~Pad() = default;
    const std::string&    name() const;
    const TypeDescriptor& caps() const;
    Element*              parent() const;
    uint64_t              add_probe(ProbeCallback cb);
    void                  remove_probe(uint64_t probe_id);
    bool                  run_probes(const PacketPtr& packet);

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
    bool link(const std::shared_ptr<SinkPad>& sink);
    void push(const PacketPtr& packet);
    bool is_linked() const;

 private:
    std::weak_ptr<SinkPad> _peer;
};

}  // namespace solis