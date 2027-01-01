#include <algorithm>
#include <cctype>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"

using namespace solis;

class ConsoleSink : public Element {
 public:
    explicit ConsoleSink(std::string name) : Element(std::move(name)), _format("auto"), _max_bytes(256) {
        add_sink_pad(std::make_shared<solis::SinkPad>("sink", solis::TypeDescriptor("any"), this,
                                                      [this](const solis::PacketPtr& pkt) { handle_packet(pkt); }));

        // Todo: Port it to other
        const auto res = solis::chain([&] { return set_properties({{"format", "auto"}, {"max-bytes", "256"}}); });
        solis::report(res, "Default ConsoleSink");
    }

    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "format") {
            _format = value;
            return solis::Result::Ok;
        } else if (key == "max-bytes") {
            _max_bytes = std::max<size_t>(1, std::stoull(value));
            return solis::Result::Ok;
        }
        return solis::Result::UnknownKey;
    }

 private:
    static std::string format_hex(const uint8_t* data, size_t len, size_t max_len) {
        std::ostringstream oss;
        oss << std::hex << std::uppercase << std::setfill('0');
        const size_t n = std::min(len, max_len);
        for (size_t i = 0; i < n; ++i) {
            if (i > 0) {
                oss << ' ';
            }
            oss << std::setw(2) << static_cast<int>(data[i]);
        }
        if (len > max_len) {
            oss << " ... (+" << std::dec << (len - max_len) << "B)";
        }
        return oss.str();
    }

    static std::string format_text(const uint8_t* data, size_t len, size_t max_len) {
        const size_t n = std::min(len, max_len);
        std::string  out;
        out.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            unsigned char c = data[i];
            if (c == '\r' || c == '\n') {
                // Strip trailing/embedded newlines to prevent double line breaks in console output
                continue;
            }
            out.push_back(std::isprint(c) ? static_cast<char>(c) : '.');
        }
        if (len > max_len) {
            out += "...";
        }
        return out;
    }

    void handle_packet(const solis::PacketPtr& pkt) {
        if (!pkt) {
            return;
        }

        std::cout << "[" << _name << "] (" << pkt->type().name << ") ";

        // 0. Zero-copy Scatter-Gather slice chain (prints each slice sequentially without flattening)
        if (pkt->has_slices()) {
            const size_t total_len = pkt->total_slice_bytes();
            size_t       remaining = _max_bytes;

            if (_format == "hex") {
                std::cout << "[" << total_len << "B] ";
            }

            for (const auto& slice : pkt->slices()) {
                if (slice.empty() || remaining == 0) {
                    continue;
                }
                const size_t chunk = std::min(slice.size, remaining);
                if (_format == "hex") {
                    std::cout << format_hex(slice.ptr, chunk, chunk);
                } else if (_format == "text" || pkt->type().name == "text/plain") {
                    std::cout << format_text(slice.ptr, chunk, chunk);
                } else {
                    bool printable = std::all_of(slice.ptr, slice.ptr + chunk, [](uint8_t c) {
                        return std::isprint(c) || c == '\r' || c == '\n' || c == '\t';
                    });
                    if (printable) {
                        std::cout << format_text(slice.ptr, chunk, chunk);
                    } else {
                        std::cout << format_hex(slice.ptr, chunk, chunk);
                    }
                }
                remaining -= chunk;
            }
            std::cout << "\n";
            return;
        }

        // 1. Legacy "text/plain" std::string fallback
        if (pkt->type().name == "text/plain") {
            if (auto str = pkt->get<std::string>()) {
                const auto* ptr = reinterpret_cast<const uint8_t*>(str->data());
                if (_format == "hex") {
                    std::cout << format_hex(ptr, str->size(), _max_bytes);
                } else {
                    std::cout << format_text(ptr, str->size(), _max_bytes);
                }
                std::cout << "\n";
                return;
            }
        }

        // 2. Legacy solis::DynamicBytes fallback
        if (auto dyn = pkt->get<solis::DynamicBytes>()) {
            const uint8_t* ptr = dyn->bytes();
            const size_t   len = dyn->size();
            if (_format == "hex") {
                std::cout << "[" << len << "B] " << format_hex(ptr, len, _max_bytes);
            } else if (_format == "text") {
                std::cout << format_text(ptr, len, _max_bytes);
            } else {
                bool printable = std::all_of(ptr, ptr + std::min(len, _max_bytes), [](uint8_t c) {
                    return std::isprint(c) || c == '\r' || c == '\n' || c == '\t';
                });
                if (printable) {
                    std::cout << format_text(ptr, len, _max_bytes);
                } else {
                    std::cout << "[" << len << "B HEX] " << format_hex(ptr, len, _max_bytes);
                }
            }
            std::cout << "\n";
            return;
        }

        // 3. Fallback for custom C++ structs or opaque payloads
        std::cout << "<binary " << pkt->size_bytes() << " bytes>\n";
    }

    std::string _format;
    size_t      _max_bytes;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(ConsoleSink, "consolesink", SOLIS_PLUGIN_API_VERSION_STR,
                               "Prints text, DynamicBytes, or hex payloads to stdout", "SOLIS Core Team",
                               SOLIS_PROPERTY("format", "string", "auto", "Output format: auto | text | hex"),
                               SOLIS_PROPERTY("max-bytes", "int", "256", "Max bytes to print per packet"))
