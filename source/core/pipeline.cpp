#include "pipeline.hpp"

namespace solis {
std::shared_ptr<Pipeline> solis::Pipeline::parse_launch(const std::string& pipeline_desc, std::string* error_msg,
                                                        bool enable_bus_watch) {
    std::istringstream       iss(pipeline_desc);
    std::vector<std::string> tokens;
    std::string              tok;
    while (iss >> tok) {
        tokens.push_back(std::move(tok));
    }
    return parse_tokens(tokens, error_msg, enable_bus_watch);
}

std::shared_ptr<Pipeline> Pipeline::parse_tokens(const std::vector<std::string>& tokens, std::string* error_msg,
                                                 bool enable_bus_watch) {
    auto set_err = [&](std::string_view msg) -> std::shared_ptr<Pipeline> {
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

    int         prev_idx = -1;
    int         curr_idx = -1;
    std::string prev_src_pad;
    bool        pending_link = false;

    for (const auto& token : tokens) {
        // Case 1: Link operator '!'
        if (token == "!") {
            if (curr_idx < 0 || pending_link) return set_err("Syntax error near '!'");
            prev_idx     = curr_idx;
            curr_idx     = -1;
            pending_link = true;
            continue;
        }

        // Case 2: Pad / Branch reference '<alias>.' or '<alias>.<pad_name>' (e.g., 'r.', 'r.src_0', 'r.sink_1')
        auto dot_pos = token.find('.');
        if (dot_pos != std::string::npos && dot_pos > 0 && token.find('=') == std::string::npos) {
            std::string ref = token.substr(0, dot_pos);
            std::string pad = token.substr(dot_pos + 1);

            auto it = alias_to_idx.find(ref);
            if (it == alias_to_idx.end()) return set_err("Unknown reference '" + ref + "'");

            size_t target_idx = it->second;
            if (pending_link) {
                if (prev_idx < 0) return set_err("Dangling '!' before '" + token + "'");
                links.push_back(
                    LinkSpec{static_cast<size_t>(prev_idx), std::move(prev_src_pad), target_idx, std::move(pad)});
                prev_src_pad.clear();
                pending_link = false;
            } else {
                prev_src_pad = std::move(pad);
            }
            curr_idx = static_cast<int>(target_idx);
            continue;
        }

        // Case 3: Property 'key=value'
        auto eq_pos = token.find('=');
        if (eq_pos != std::string::npos) {
            if (curr_idx < 0) return set_err("Property '" + token + "' specified before element");
            std::string key = token.substr(0, eq_pos);
            std::string val = token.substr(eq_pos + 1);

            // Strip surrounding quotes if parse_launch used simple whitespace splitting
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
            }

            if (key == "name") {
                specs[curr_idx].alias = val;
                alias_to_idx[val]     = static_cast<size_t>(curr_idx);
            } else {
                specs[curr_idx].properties.emplace_back(std::move(key), std::move(val));
            }
            continue;
        }

        // Case 4: New element name (e.g., "timersrc")
        curr_idx = static_cast<int>(specs.size());
        specs.push_back(ElementSpec{token, "", {}});

        if (pending_link && prev_idx >= 0) {
            links.push_back(
                LinkSpec{static_cast<size_t>(prev_idx), std::move(prev_src_pad), static_cast<size_t>(curr_idx), ""});
            prev_src_pad.clear();
            pending_link = false;
        }
    }

    if (pending_link) return set_err("Syntax error: trailing '!'");

    // --- STEP 2: Instantiate elements, apply properties, and link pads ---
    auto& pm   = PluginManager::instance();
    auto  pipe = std::make_shared<Pipeline>("solis_pipeline");

    auto bus = pipe->get_bus();

    // Push Watch: prints log immediately on the posting thread with zero queue latency
    uint64_t watch_id = 0;
    if (enable_bus_watch) {
        watch_id = bus->add_watch(
            [](const solis::MessagePtr& msg) -> bool {
                if (!msg) return true;
                LogConfig::instance().print_bus_message(*msg);
                return true;  // Keep watch active
            },
            solis::MessageType::ANY);
    }

    for (size_t i = 0; i < specs.size(); ++i) {
        const auto& spec      = specs[i];
        std::string inst_name = spec.alias.empty() ? (spec.type + "_" + std::to_string(i)) : spec.alias;

        auto elem = pm.create_element(spec.type, inst_name);
        if (!elem) return set_err("Unknown element '" + spec.type + "'");
        elem->set_type_name(spec.type);

        pipe->add_element(elem);

        for (const auto& [k, v] : spec.properties) {
            if (auto result = elem->set_property(k, v); is_err(result)) set_err(result_to_string(result));
        }
    }

    for (const auto& [src_idx, src_pad_name, dst_idx, dst_pad_name] : links) {
        auto& src_elem = pipe->_elements[src_idx];
        auto& dst_elem = pipe->_elements[dst_idx];

        auto src_pad = src_pad_name.empty()
                           ? src_elem->request_src_pad()
                           : (src_elem->get_src_pad(src_pad_name) ? src_elem->get_src_pad(src_pad_name)
                                                                  : src_elem->request_src_pad(src_pad_name));

        auto dst_pad = dst_pad_name.empty()
                           ? dst_elem->request_sink_pad()
                           : (dst_elem->get_sink_pad(dst_pad_name) ? dst_elem->get_sink_pad(dst_pad_name)
                                                                   : dst_elem->request_sink_pad(dst_pad_name));

        if (!src_pad || !dst_pad) {
            return set_err("Failed to link " + src_elem->name() + " -> " + dst_elem->name() + ": pad not found");
        }

        if (auto res = src_pad->link(dst_pad); is_err(res)) {
            return set_err(result_to_string(res));
        }
    }

    if (watch_id) bus->remove_watch(watch_id);

    return pipe;
}

void Pipeline::add_element(const std::shared_ptr<Element>& elem) {
    if (!elem) return;
    std::lock_guard<std::mutex> lock(_mutex);
    elem->set_bus(_pipeline_bus);  // Automatically connects plugin to Pipeline's Bus
    _elements.push_back(elem);
}

std::shared_ptr<Element> Pipeline::get_element_by_name(const std::string& name) const {
    std::lock_guard<std::mutex> lock(_mutex);
    for (const auto& elem : _elements) {
        if (elem->name() == name) {
            return elem;
        }
    }
    return nullptr;
}

BusPtr Pipeline::get_bus() const noexcept { return _pipeline_bus; }

Result Pipeline::on_state_change(State old_s, State new_s) {
    if (new_s > old_s) {
        // Start from downstream (sink) to upstream (source)
        for (auto it = _elements.rbegin(); it != _elements.rend(); ++it) {
            if (auto result = (*it)->set_state(new_s); is_err(result)) return result;
        }
    } else {
        // Stop from upstream (source) to downstream (sink)
        for (auto& elem : _elements) {
            if (auto result = elem->set_state(new_s); is_err(result)) return result;
        }
    }
    return Result::Ok;
}

}  // namespace solis