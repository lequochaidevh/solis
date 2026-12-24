#include "pipeline.hpp"

namespace solis {
namespace {

    std::string escape_mermaid_label(const std::string& raw) {
        std::string out;
        out.reserve(raw.size());
        for (char c : raw) {
            if (c == '"') {
                out += "'";
            } else if (c == '\n' || c == '\r') {
                out += ' ';
            } else {
                out += c;
            }
        }
        return out;
    }

    std::string sanitize_node_id(size_t index, const std::string& name) {
        std::string id = "n" + std::to_string(index) + "_";
        for (char c : name) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
                id += c;
            } else {
                id += '_';
            }
        }
        return id;
    }

}  // namespace

std::string Pipeline::to_mermaid(const std::string& direction, bool include_properties) const {
    std::lock_guard<std::mutex> lock(_mutex);

    std::ostringstream oss;
    oss << "flowchart " << (direction.empty() ? "LR" : direction) << "\n";

    if (_elements.empty()) {
        oss << "    empty[\"Empty Pipeline\"]\n";
        return oss.str();
    }

    // Map raw Element* -> Mermaid node ID and display metadata
    std::unordered_map<const Element*, std::string> elem_to_id;
    elem_to_id.reserve(_elements.size());

    for (size_t i = 0; i < _elements.size(); ++i) {
        const auto& elem = _elements[i];
        if (!elem) continue;

        const std::string node_id = sanitize_node_id(i, elem->name());
        elem_to_id[elem.get()]    = node_id;

        // Build multi-line node label: "alias (plugin_type)" when aliased, or "plugin_type_idx" otherwise
        std::string display_title = elem->name();
        const auto& tname         = elem->type_name();
        if (!tname.empty() && display_title != tname && display_title.rfind(tname + "_", 0) != 0) {
            display_title = tname + " <br>" + display_title;
        }
        std::string label = "<b>" + escape_mermaid_label(display_title) + "</b>";

        if (include_properties) {
            const auto& props = elem->properties();
            // Show key properties first (location, device, routes, framing, host/port)
            static const std::vector<std::string> priority_keys = {"device",   "location", "routes", "host",  "port",
                                                                   "interval", "max-size", "leaky",  "format"};

            std::vector<std::string> sorted_keys;
            sorted_keys.reserve(props.size());
            for (const auto& [k, v] : props) {
                if (!v.empty() && k != "name") {
                    sorted_keys.push_back(k);
                }
            }
            std::sort(sorted_keys.begin(), sorted_keys.end(), [&](const std::string& a, const std::string& b) {
                auto it_a = std::find(priority_keys.begin(), priority_keys.end(), a);
                auto it_b = std::find(priority_keys.begin(), priority_keys.end(), b);
                if (it_a != priority_keys.end() && it_b != priority_keys.end()) return it_a < it_b;
                if (it_a != priority_keys.end()) return true;
                if (it_b != priority_keys.end()) return false;
                return a < b;
            });

            for (const auto& k : sorted_keys) {
                const auto& v = props.at(k);
                label += "<br/>" + escape_mermaid_label(k) + "=" + escape_mermaid_label(v);
            }
        }

        // Choose Mermaid shape by topology role:
        // - Source (no sink pads): stadium (["..."])
        // - Sink (no src pads):    stadium (["..."])
        // - Branching/Router (>1 src pads or router/tee): diamond/hexagon {{"..."}}
        // - Standard Transform:    rounded rectangle ("...")
        size_t src_count = 0;
        elem->for_each_src_pad([&](const std::shared_ptr<SrcPad>&) { ++src_count; });

        const bool is_source = !elem->has_sink_pads() && elem->has_src_pads();
        const bool is_sink   = elem->has_sink_pads() && !elem->has_src_pads();
        const bool is_branch = (src_count > 1) || (elem->name().find("tee") != std::string::npos) ||
                               (elem->name().find("router") != std::string::npos);

        oss << "    " << node_id;
        if (is_source || is_sink) {
            oss << "([\"" << label << "\"])";
        } else if (is_branch) {
            oss << "{{\"" << label << "\"}}";
        } else {
            oss << "(\"" << label << "\")";
        }
        oss << "\n";
    }

    oss << "\n";

    // Parse router routes map (pad_name -> topic pattern) if present to enrich edge labels
    auto extract_router_topics = [](const Element* elem) -> std::unordered_map<std::string, std::string> {
        std::unordered_map<std::string, std::string> pad_topics;
        const std::string                            routes_str = elem->get_property("routes");
        if (routes_str.empty()) return pad_topics;

        std::stringstream ss(routes_str);
        std::string       entry;
        while (std::getline(ss, entry, ';')) {
            const auto colon = entry.find(':');
            if (colon == std::string::npos) continue;
            std::string topic = entry.substr(0, colon);
            std::string pad   = entry.substr(colon + 1);
            // Trim whitespace
            auto trim_str = [](std::string& s) {
                while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
                while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
            };
            trim_str(topic);
            trim_str(pad);
            if (!pad.empty() && !topic.empty()) {
                if (!pad_topics[pad].empty()) pad_topics[pad] += ", ";
                pad_topics[pad] += topic;
            }
        }
        return pad_topics;
    };

    // Emit directed edges for every linked SrcPad -> SinkPad
    for (const auto& elem : _elements) {
        if (!elem) continue;
        const auto it_src_id = elem_to_id.find(elem.get());
        if (it_src_id == elem_to_id.end()) continue;

        const auto router_topics = extract_router_topics(elem.get());

        // Sort src pads by name for deterministic diagram output
        std::vector<std::shared_ptr<SrcPad>> sorted_pads;
        elem->for_each_src_pad([&](const std::shared_ptr<SrcPad>& pad) {
            if (pad) sorted_pads.push_back(pad);
        });
        std::sort(sorted_pads.begin(), sorted_pads.end(),
                  [](const auto& a, const auto& b) { return a->name() < b->name(); });

        for (const auto& src_pad : sorted_pads) {
            auto peer_pad = src_pad->peer();
            if (!peer_pad || !peer_pad->parent()) continue;

            const auto it_dst_id = elem_to_id.find(peer_pad->parent());
            if (it_dst_id == elem_to_id.end()) continue;

            // Format edge label: show non-default pad names (e.g. tee's src_0, router's src_1 [sensor.*])
            std::string edge_label;
            const bool  show_src = (src_pad->name() != "src") || (sorted_pads.size() > 1);
            const bool  show_dst = (peer_pad->name() != "sink");

            if (show_src && show_dst) {
                edge_label = src_pad->name() + " → " + peer_pad->name();
            } else if (show_src) {
                edge_label = src_pad->name();
            } else if (show_dst) {
                edge_label = peer_pad->name();
            }

            const auto it_topic = router_topics.find(src_pad->name());
            if (it_topic != router_topics.end()) {
                if (!edge_label.empty()) edge_label += " ";
                edge_label += "[" + it_topic->second + "]";
            }

            oss << "    " << it_src_id->second << " -->";
            if (!edge_label.empty()) {
                oss << "|\"" << escape_mermaid_label(edge_label) << "\"|";
            }
            oss << " " << it_dst_id->second << "\n";
        }
    }

    return oss.str();
}

}  // namespace solis