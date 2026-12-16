#include "plugin/plugin_abi.hpp"
#include <mutex>
#include <vector>

class Tee : public solis::Element {
 public:
    explicit Tee(std::string name) : Element(std::move(name)) {
        auto sink = std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("any"), this, [this](const solis::PacketPtr& pkt) {
                std::lock_guard<std::mutex> lock(_mtx);
                for (const auto& src : _branches) {
                    src->push(pkt);  // Zero-copy: Only increase ref-count of shared_ptr
                }
            });
        add_sink_pad(sink);
    }

    // auto gen new pad: src_0, src_1, src_2...
    std::shared_ptr<solis::SrcPad> request_src_pad(const std::string& name_prefix = "src") override {
        std::lock_guard<std::mutex> lock(_mtx);
        std::string                 pad_name = name_prefix + "_" + std::to_string(_branches.size());
        auto                        pad = std::make_shared<solis::SrcPad>(pad_name, solis::TypeDescriptor("any"), this);
        _branches.push_back(pad);
        add_src_pad(pad);
        return pad;
    }

 private:
    std::mutex                                  _mtx;
    std::vector<std::shared_ptr<solis::SrcPad>> _branches;
};

SOLIS_DEFINE_PLUGIN(Tee, "tee", SOLIS_PLUGIN_API_VERSION_STR, "Splits incoming stream into multiple zero-copy branches",
                    "SOLIS Core Team")
