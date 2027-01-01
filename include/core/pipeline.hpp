#pragma once
#include "element.hpp"
#include "plugin_manager.hpp"
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace solis {

class Pipeline : public Element {
 public:
    explicit Pipeline(std::string name = "pipeline")
        : Element(std::move(name)), _pipeline_bus(std::make_shared<Bus>()) {
        set_bus(_pipeline_bus);
    }
    ~Pipeline() override { std::cout << "\n" << result_to_string(set_state(State::SOLIS_NULL)) << "\n"; }
    // Parse from a single description string (used in user C++ code)
    static std::shared_ptr<Pipeline> parse_launch(const std::string& pipeline_desc, std::string* error_msg = nullptr,
                                                  bool enable_bus_watch = true);
    // Parse from a token array (used directly from CLI argc/argv in solis-launch)
    static std::shared_ptr<Pipeline> parse_tokens(const std::vector<std::string>& tokens,
                                                  std::string* error_msg = nullptr, bool enable_bus_watch = true);
    void                             add_element(const std::shared_ptr<Element>& elem);
    std::shared_ptr<Element>         get_element_by_name(const std::string& name) const;
    BusPtr                           get_bus() const noexcept;

    // RO Helper - Only support static pipeline initialization
    template <typename Func>
    void for_each_element(Func&& fn) const {
        std::lock_guard<std::mutex> lock(_mutex);
        for (const auto& elem : _elements) fn(elem);
    }

    // Export the pipeline topology as a Mermaid flowchart diagram
    std::string to_mermaid(const std::string& direction = "LR", bool include_properties = true) const;

 protected:
    solis::Result on_state_change(State old_s, State new_s) override;

 private:
    struct ElementSpec {
        std::string                                      type;
        std::string                                      alias;
        std::vector<std::pair<std::string, std::string>> properties;
    };
    struct LinkSpec {
        size_t      src_idx{0};
        std::string src_pad;  // Empty means default request_src_pad("src")
        size_t      dst_idx{0};
        std::string dst_pad;  // Empty means default request_sink_pad("sink")
    };
    mutable std::mutex                    _mutex;
    std::vector<std::shared_ptr<Element>> _elements;
    BusPtr                                _pipeline_bus;
};

}  // namespace solis
