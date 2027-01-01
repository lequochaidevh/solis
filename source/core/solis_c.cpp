#include "core/solis_c.h"
#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/pipeline.hpp"
#include "core/plugin_manager.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

struct solis_pipeline_s {
    std::shared_ptr<solis::Pipeline> ptr;
};

namespace {

void copy_cstr(char* dst, size_t dst_size, const std::string& src) {
    if (!dst || dst_size == 0) return;
    const size_t n = std::min(dst_size - 1, src.size());
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

}  // namespace

extern "C" {

void solis_c_scan_plugins(const char* dir_path) {
    if (dir_path && dir_path[0] != '\0') {
        solis::PluginManager::instance().scan_directory(dir_path);
    }
}

solis_pipeline_t* solis_c_pipeline_parse_launch(const char* pipeline_desc, char* err_buf, size_t err_buf_size) {
    if (!pipeline_desc) {
        copy_cstr(err_buf, err_buf_size, "pipeline_desc is null");
        return nullptr;
    }

    std::string err_msg;
    auto        pipe = solis::Pipeline::parse_launch(pipeline_desc, &err_msg);
    if (!pipe) {
        copy_cstr(err_buf, err_buf_size, err_msg);
        return nullptr;
    }

    return new solis_pipeline_s{std::move(pipe)};
}

void solis_c_pipeline_destroy(solis_pipeline_t* pipe) {
    if (!pipe) return;
    if (pipe->ptr) {
        is_err(pipe->ptr->set_state(solis::State::SOLIS_NULL));
    }
    delete pipe;
}

bool solis_c_pipeline_set_state(solis_pipeline_t* pipe, solis_c_state_t state) {
    if (!pipe || !pipe->ptr) return false;
    return is_ok(pipe->ptr->set_state(static_cast<solis::State>(state)));
}

bool solis_c_pipeline_set_property(solis_pipeline_t* pipe, const char* element_name, const char* key,
                                   const char* value) {
    if (!pipe || !pipe->ptr || !element_name || !key || !value) return false;
    auto elem = pipe->ptr->get_element_by_name(element_name);
    if (!elem) return false;
    if (is_err(elem->set_property(key, value))) return false;
    return true;
}

bool solis_c_pipeline_get_property(solis_pipeline_t* pipe, const char* element_name, const char* key, char* out_buf,
                                   size_t out_buf_size) {
    if (!pipe || !pipe->ptr || !element_name || !key || !out_buf || out_buf_size == 0) return false;
    auto elem = pipe->ptr->get_element_by_name(element_name);
    if (!elem) return false;
    copy_cstr(out_buf, out_buf_size, elem->get_property(key));
    return true;
}

char* solis_c_pipeline_to_mermaid(solis_pipeline_t* pipe, const char* direction, bool include_props) {
    if (!pipe || !pipe->ptr) return nullptr;
    const std::string diagram = pipe->ptr->to_mermaid(direction ? direction : "LR", include_props);
    char*             out     = static_cast<char*>(std::malloc(diagram.size() + 1));
    if (out) {
        std::memcpy(out, diagram.data(), diagram.size() + 1);
    }
    return out;
}

void solis_c_string_free(char* str) { std::free(str); }

bool solis_c_bus_timed_pop(solis_pipeline_t* pipe, int timeout_ms, uint32_t filter_mask, solis_c_message_t* out_msg) {
    if (!pipe || !pipe->ptr || !out_msg) return false;
    auto bus = pipe->ptr->get_bus();
    if (!bus) return false;

    const auto filter = static_cast<solis::MessageType>(filter_mask);
    auto msg = (timeout_ms < 0) ? bus->pop(filter) : bus->timed_pop(std::chrono::milliseconds(timeout_ms), filter);
    if (!msg) return false;

    out_msg->type         = static_cast<uint32_t>(msg->type);
    out_msg->code         = msg->code;
    out_msg->timestamp_ns = msg->timestamp_ns;
    copy_cstr(out_msg->source_name, sizeof(out_msg->source_name), msg->source_name);
    copy_cstr(out_msg->text, sizeof(out_msg->text), msg->text);
    copy_cstr(out_msg->debug_info, sizeof(out_msg->debug_info), msg->debug_info);
    return true;
}

}  // extern "C"
