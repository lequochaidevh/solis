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
    const std::string&    name() const;
    const TypeDescriptor& caps() const;
    Element*              parent() const;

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

 private:
    std::weak_ptr<SinkPad> _peer;
};

}  // namespace solis