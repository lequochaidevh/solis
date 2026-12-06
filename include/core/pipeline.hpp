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

        // --- STEP 1: Parse tokens into clean data specs ---
        std::vector<ElementSpec>                specs;
        std::vector<LinkSpec>                   links;
        std::unordered_map<std::string, size_t> alias_to_idx;

        int  prev_idx     = -1;
        int  curr_idx     = -1;
        bool pending_link = false;

        for (const auto& token : tokens) {
            // Case 1: Link operator '!'
            if (token == "!") {
                if (curr_idx < 0) return set_err("Syntax error near '!'");
                prev_idx     = curr_idx;
                curr_idx     = -1;
                pending_link = true;
                continue;
            }

            // Case 2: Branch reference 't.'
            if (!pending_link && token.size() > 1 && token.back() == '.') {
                std::string ref = token.substr(0, token.size() - 1);
                auto        it  = alias_to_idx.find(ref);
                if (it == alias_to_idx.end()) return set_err("Unknown reference '" + ref + "'");
                curr_idx = static_cast<int>(it->second);
                continue;
            }

            // Case 3: Property 'key=value'
            auto eq_pos = token.find('=');
            if (eq_pos != std::string::npos) {
                if (curr_idx < 0) return set_err("Property '" + token + "' specified before element");
                std::string key = token.substr(0, eq_pos);
                std::string val = token.substr(eq_pos + 1);

                if (key == "name") {
                    specs[curr_idx].alias = val;
                    alias_to_idx[val]     = static_cast<size_t>(curr_idx);
                }
                specs[curr_idx].properties.emplace_back(std::move(key), std::move(val));
                continue;
            }

            // Case 4: New element name (e.g., "timer-src")
            curr_idx = static_cast<int>(specs.size());
            specs.push_back(ElementSpec{token, "", {}});

            if (pending_link && prev_idx >= 0) {
                links.push_back(LinkSpec{static_cast<size_t>(prev_idx), static_cast<size_t>(curr_idx)});
                pending_link = false;
            }
        }

        if (pending_link) return set_err("Syntax error: trailing '!'");

        // --- STEP 2: Instantiate elements, apply properties, and link pads ---
        auto& pm   = PluginManager::instance();
        auto  pipe = std::make_shared<Pipeline>("solis_pipeline");

        for (size_t i = 0; i < specs.size(); ++i) {
            const auto& spec      = specs[i];
            std::string inst_name = spec.alias.empty() ? (spec.type + "_" + std::to_string(i)) : spec.alias;

            auto elem = pm.create_element(spec.type, inst_name);
            if (!elem) return set_err("Unknown element '" + spec.type + "'");

            for (const auto& [k, v] : spec.properties) {
                elem->set_property(k, v);
            }

            pipe->add_element(elem);
        }

        for (const auto& [src_idx, dst_idx] : links) {
            auto src_elem = pipe->_elements[src_idx];
            auto dst_elem = pipe->_elements[dst_idx];
            auto src_pad  = src_elem->request_src_pad();
            auto sink_pad = dst_elem->get_sink_pad();

            if (!src_pad || !sink_pad || !src_pad->link(sink_pad)) {
                return set_err("Failed to link " + src_elem->name() + " -> " + dst_elem->name());
            }
        }

        return pipe;
    }

    void add_element(const std::shared_ptr<Element>& elem) {
        if (!elem) return;
        _elements.push_back(elem);
    }

    std::shared_ptr<Element> get_element_by_name(const std::string& name) const {
        for (const auto& elem : _elements) {
            if (elem->name() == name) {
                return elem;
            }
        }
        return nullptr;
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
    struct ElementSpec {
        std::string                                      type;
        std::string                                      alias;
        std::vector<std::pair<std::string, std::string>> properties;
    };

    struct LinkSpec {
        size_t src_idx;
        size_t dst_idx;
    };

    std::vector<std::shared_ptr<Element>> _elements;
};

}  // namespace solis
