#pragma once
#include "packet.hpp"
#include <functional>
#include <memory>
#include <string>

namespace solis {

class Element;
class SinkPad;

class Pad {
 public:
    enum class Direction { SRC, SINK };

    Pad(std::string name, Direction dir, TypeDescriptor caps, Element* parent)
        : _name(std::move(name)), _direction(dir), _caps(std::move(caps)), _parent(parent) {}
    virtual ~Pad() = default;

    const std::string&    name() const { return _name; }
    const TypeDescriptor& caps() const { return _caps; }
    Element*              parent() const { return _parent; }

 protected:
    std::string    _name;
    Direction      _direction;
    TypeDescriptor _caps;
    Element*       _parent;
};

class SinkPad : public Pad {
 public:
    using ChainCallback = std::function<void(const PacketPtr&)>;

    SinkPad(std::string name, TypeDescriptor caps, Element* parent, ChainCallback cb)
        : Pad(std::move(name), Direction::SINK, std::move(caps), parent), _chain_cb(std::move(cb)) {}

    void receive(const PacketPtr& packet) {
        if (_chain_cb) {
            _chain_cb(packet);
        }
    }

 private:
    ChainCallback _chain_cb;
};

class SrcPad : public Pad {
 public:
    SrcPad(std::string name, TypeDescriptor caps, Element* parent)
        : Pad(std::move(name), Direction::SRC, std::move(caps), parent) {}

    bool link(const std::shared_ptr<SinkPad>& sink) {
        if (!sink || !_caps.is_compatible_with(sink->caps())) {
            return false;  // Type mismatch!
        }
        _peer = sink;
        return true;
    }

    void push(const PacketPtr& packet) {
        if (auto peer = _peer.lock()) {
            peer->receive(packet);
        }
    }

 private:
    std::weak_ptr<SinkPad> _peer;
};

}  // namespace solis