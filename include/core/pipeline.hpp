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
    explicit Pipeline(std::string name = "pipeline") : Element(std::move(name)) {}

    ~Pipeline() override { set_state(State::SOLIS_NULL); }

    // Parse from a single description string (used in user C++ code)
    static std::shared_ptr<Pipeline> parse_launch(const std::string& pipeline_desc, std::string* error_msg = nullptr) {
        std::istringstream       iss(pipeline_desc);
        std::vector<std::string> tokens;
        std::string              tok;
        while (iss >> tok) {
            tokens.push_back(std::move(tok));
        }
        return parse_tokens(tokens, error_msg);
    }

    // Parse from a token array (used directly from CLI argc/argv in solis-launch)
    static std::shared_ptr<Pipeline> parse_tokens(const std::vector<std::string>& tokens,
                                                  std::string*                    error_msg = nullptr) {
        auto set_err = [&](const std::string& msg) -> std::shared_ptr<Pipeline> {
            if (error_msg)
                *error_msg = msg;
            else
                std::cerr << "[Pipeline] " << msg << "\n";
            return nullptr;
        };

        if (tokens.empty()) return set_err("Empty pipeline description");

        auto& pm   = PluginManager::instance();
        auto  pipe = std::make_shared<Pipeline>("solis_pipeline");

        std::vector<std::pair<std::shared_ptr<Element>, std::shared_ptr<Element>>> links;
        std::shared_ptr<Element>                                                   prev_elem    = nullptr;
        std::shared_ptr<Element>                                                   current_elem = nullptr;
        bool                                                                       pending_link = false;

        for (const auto& token : tokens) {
            if (token == "!") {
                if (!current_elem) return set_err("Syntax error near '!'");
                prev_elem    = current_elem;
                current_elem = nullptr;
                pending_link = true;
                continue;
            }

            // Branch reference (e.g., "t.")
            if (!pending_link && token.size() > 1 && token.back() == '.') {
                std::string ref_name = token.substr(0, token.size() - 1);
                auto        ref_elem = pipe->get_element_by_name(ref_name);
                if (!ref_elem) return set_err("Unknown element reference '" + ref_name + "'");
                current_elem = ref_elem;
                continue;
            }

            auto eq_pos = token.find('=');
            if (eq_pos == std::string::npos) {
                // Instantiate new element
                std::string inst_name = token + "_" + std::to_string(pipe->_elements.size());
                current_elem          = pm.create_element(token, inst_name);
                if (!current_elem) return set_err("Unknown element '" + token + "'");

                pipe->add_element(current_elem);

                if (pending_link && prev_elem) {
                    links.emplace_back(prev_elem, current_elem);
                    pending_link = false;
                }
            } else {
                // Apply key=value property to the current element
                if (!current_elem) return set_err("Property '" + token + "' specified before element");
                std::string key = token.substr(0, eq_pos);
                std::string val = token.substr(eq_pos + 1);
                if (key == "name") {
                    pipe->register_named_element(val, current_elem);
                }
                current_elem->set_property(key, val);
            }
        }

        if (pending_link) return set_err("Syntax error: trailing '!'");

        // Link all connected elements across the graph
        for (auto& [src_elem, dst_elem] : links) {
            auto src_pad  = src_elem->request_src_pad();
            auto sink_pad = dst_elem->get_sink_pad();
            if (!src_pad || !sink_pad || !src_pad->link(sink_pad)) {
                return set_err("Failed to link " + src_elem->name() + " -> " + dst_elem->name() + " (Type mismatch)");
            }
        }

        return pipe;
    }

    void add_element(const std::shared_ptr<Element>& elem) {
        if (!elem) return;
        _elements.push_back(elem);
        _named_elements[elem->name()] = elem;
    }

    std::shared_ptr<Element> get_element_by_name(const std::string& name) const {
        auto it = _named_elements.find(name);
        return (it != _named_elements.end()) ? it->second : nullptr;
    }

 protected:
    bool on_state_change(State old_s, State new_s) override {
        if (new_s > old_s) {
            // Start from downstream (sink) to upstream (source)
            for (auto it = _elements.rbegin(); it != _elements.rend(); ++it) {
                if (!(*it)->set_state(new_s)) return false;
            }
        } else {
            // Stop from upstream (source) to downstream (sink)
            for (auto& elem : _elements) {
                if (!elem->set_state(new_s)) return false;
            }
        }
        return true;
    }

 private:
    void register_named_element(const std::string& alias, const std::shared_ptr<Element>& elem) {
        _named_elements[alias] = elem;
    }

    std::vector<std::shared_ptr<Element>>                     _elements;
    std::unordered_map<std::string, std::shared_ptr<Element>> _named_elements;
};

}  // namespace solis
