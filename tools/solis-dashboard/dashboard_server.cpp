#include "dashboard_server.hpp"
#include "core/plugin_manager.hpp"
#include "embedded_ui.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <iostream>
#include <utility>

namespace solis::web {

using json = nlohmann::json;

DashboardServer::DashboardServer(std::shared_ptr<Pipeline> pipeline, uint16_t port)
    : _pipeline(std::move(pipeline)), _port(port) {}

DashboardServer::~DashboardServer() { stop(); }

Result DashboardServer::start() {
    if (!_pipeline) {
        return Result::InvalidArgument;
    }
    if (_running.exchange(true)) {
        return Result::InvalidStateTransition;
    }

    _net_thread   = std::thread(&DashboardServer::run_event_loop, this);
    _stats_thread = std::thread(&DashboardServer::run_telemetry_loop, this);
    return Result::Ok;
}

void DashboardServer::stop() {
    if (!_running.exchange(false)) {
        return;
    }

    if (auto bus = _pipeline->get_bus(); bus && _bus_watch_id != 0) {
        bus->remove_watch(_bus_watch_id);
        _bus_watch_id = 0;
    }

    if (_loop) {
        _loop->defer([this]() {
            if (_listen_socket) {
                us_listen_socket_close(0, _listen_socket);
                _listen_socket = nullptr;
            }
        });
    }

    if (_stats_thread.joinable()) {
        _stats_thread.join();
    }
    if (_net_thread.joinable()) {
        _net_thread.join();
    }
}

void DashboardServer::broadcast_topology() {
    if (!_running.load() || !_loop) {
        return;
    }

    json payload = {{"topic", "topology"}, {"mermaid", _pipeline->to_mermaid("LR", true)}};

    _loop->defer([this, serialized = payload.dump()]() {
        if (_app) {
            _app->publish("topology", serialized, uWS::OpCode::TEXT);
        }
    });
}

void DashboardServer::run_event_loop() {
    _loop = uWS::Loop::get();

    uWS::App app;
    _app = &app;

    app.ws<PerSocketData>(
        "/ws",
        {.compression      = uWS::DISABLED,
         .maxPayloadLength = 64 * 1024,
         .idleTimeout      = 120,
         .open =
             [this](auto* ws) {
                 ws->subscribe("telemetry");
                 ws->subscribe("bus");
                 ws->subscribe("topology");

                 // Push initial Mermaid graph and complete element property schemas
                 json init_topo = {{"topic", "topology"}, {"mermaid", _pipeline->to_mermaid("LR", true)}};
                 ws->send(init_topo.dump(), uWS::OpCode::TEXT);
                 ws->send(serialize_elements_schema(), uWS::OpCode::TEXT);
             },
         .message = [this](auto* ws, std::string_view message, uWS::OpCode /*op*/) { handle_ws_command(ws, message); },
         .close   = [](auto* /*ws*/, int /*code*/, std::string_view /*message*/) {}});

    app.get("/", [](auto* res, auto* /*req*/) {
        res->writeStatus("200 OK");
        res->writeHeader("Content-Type", "text/html; charset=utf-8");
        res->writeHeader("Cache-Control", "no-store");
        res->end(kEmbeddedIndexHtml);
    });

    app.get("/mermaid.min.js", [](auto* res, auto* /*req*/) {
        res->writeStatus("200 OK");
        res->writeHeader("Content-Type", "application/javascript; charset=utf-8");
        res->writeHeader("Cache-Control", "no-store");
        res->end(kEmbeddedMermaidJs);
    });

    app.get("/favicon.ico", [](auto* res, auto* /*req*/) {
        res->writeStatus("204 No Content");
        res->end();
    });

    app.listen(_port, [this](us_listen_socket_t* sock) {
        _listen_socket = sock;
        if (sock) {
            std::cout << "[solis-dashboard] Listening on http://0.0.0:" << _port << '\n';
        } else {
            std::cerr << "[solis-dashboard] Failed to bind port " << _port << '\n';
            _running.store(false);
        }
    });

    if (auto bus = _pipeline->get_bus()) {
        _bus_watch_id = bus->add_watch(
            [this](const MessagePtr& msg) -> bool {
                if (!msg || !_running.load()) {
                    return false;
                }
                std::string serialized = serialize_bus_message(*msg);
                _loop->defer([this, payload = std::move(serialized)]() {
                    if (_app) {
                        _app->publish("bus", payload, uWS::OpCode::TEXT);
                    }
                });
                return true;
            },
            MessageType::ANY);
    }

    app.run();
    _app  = nullptr;
    _loop = nullptr;
}

void DashboardServer::run_telemetry_loop() {
    using namespace std::chrono_literals;

    while (_running.load()) {
        std::this_thread::sleep_for(50ms);
        if (!_running.load() || !_loop) {
            break;
        }

        const auto now_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count();

        json tick = {{"topic", "telemetry"}, {"timestamp_ns", now_ns}};

        _loop->defer([this, payload = tick.dump()]() {
            if (_app) {
                _app->publish("telemetry", payload, uWS::OpCode::TEXT);
            }
        });
    }
}

void DashboardServer::handle_ws_command(uWS::WebSocket<false, true, PerSocketData>* ws, std::string_view raw_json) {
    json req = json::parse(raw_json, nullptr, false);
    if (req.is_discarded() || !req.contains("cmd")) {
        json err = {{"topic", "rpc_reply"},
                    {"code", static_cast<int>(Result::InvalidArgument)},
                    {"message", result_to_string(Result::InvalidArgument)}};
        ws->send(err.dump(), uWS::OpCode::TEXT);
        return;
    }

    const std::string cmd = req.value("cmd", "");
    Result            res = Result::UnknownKey;

    if (cmd == "set_property") {
        const std::string elem_name = req.value("element", "");
        const std::string key       = req.value("key", "");
        const std::string val       = req.value("value", "");

        auto elem = _pipeline->get_element_by_name(elem_name);
        if (!elem) {
            res = Result::ElementNotFound;
        } else {
            res = elem->set_property(key, val);
            if (is_ok(res)) {
                broadcast_topology();
            }
        }
    } else if (cmd == "set_state") {
        const std::string state_str = req.value("state", "");
        State             target    = State::SOLIS_NULL;
        if (!parse_state(state_str, target)) {
            res = Result::InvalidValue;
        } else {
            res = _pipeline->set_state(target);
            if (is_ok(res)) {
                broadcast_topology();
            }
        }
    } else if (cmd == "ack_error") {
        const std::string elem_name = req.value("element", "");
        auto              elem      = _pipeline->get_element_by_name(elem_name);
        res                         = elem ? elem->acknowledge_property_error() : Result::ElementNotFound;
    } else if (cmd == "get_topology") {
        broadcast_topology();
        ws->send(serialize_elements_schema(), uWS::OpCode::TEXT);
        res = Result::Ok;
    }

    json reply = {
        {"topic", "rpc_reply"}, {"cmd", cmd}, {"code", static_cast<int>(res)}, {"message", result_to_string(res)}};
    ws->send(reply.dump(), uWS::OpCode::TEXT);
}

std::string DashboardServer::serialize_elements_schema() const {
    const auto& loaded = PluginManager::instance().loaded_plugins();
    json        elems  = json::array();

    _pipeline->for_each_element([&](const std::shared_ptr<Element>& elem) {
        if (!elem) {
            return;
        }

        const std::string type_name = elem->type_name();
        json              props     = json::array();

        auto it = loaded.find(type_name);
        if (it != loaded.end() && it->second) {
            const auto& meta = it->second->metadata;
            if (meta.properties && meta.property_count > 0) {
                for (std::size_t i = 0; i < meta.property_count; ++i) {
                    const auto& p = meta.properties[i];
                    if (!p.name) {
                        continue;
                    }
                    props.push_back({{"name", p.name},
                                     {"type", p.type_name ? p.type_name : "string"},
                                     {"default", p.default_value ? p.default_value : ""},
                                     {"desc", p.description ? p.description : ""}});
                }
            }
        }

        elems.push_back({{"name", elem->name()}, {"type", type_name}, {"properties", std::move(props)}});
    });

    json msg = {{"topic", "elements_schema"}, {"elements", std::move(elems)}};
    return msg.dump();
}

std::string DashboardServer::serialize_bus_message(const Message& msg) {
    json j = {{"topic", "bus"},
              {"type", static_cast<int>(msg.type)},
              {"source", msg.source_name},
              {"text", msg.text},
              {"debug", msg.debug_info},
              {"code", msg.code},
              {"timestamp_ns", msg.timestamp_ns}};
    return j.dump();
}

bool DashboardServer::parse_state(std::string_view state_str, State& out_state) noexcept {
    if (state_str == "NULL" || state_str == "SOLIS_NULL") {
        out_state = State::SOLIS_NULL;
        return true;
    }
    if (state_str == "READY" || state_str == "SOLIS_READY") {
        out_state = State::SOLIS_READY;
        return true;
    }
    if (state_str == "PAUSED" || state_str == "SOLIS_PAUSED") {
        out_state = State::SOLIS_PAUSED;
        return true;
    }
    if (state_str == "PLAYING" || state_str == "SOLIS_PLAYING") {
        out_state = State::SOLIS_PLAYING;
        return true;
    }
    return false;
}

}  // namespace solis::web
