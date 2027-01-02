#pragma once

#include "core/pipeline.hpp"
#include "core/result.hpp"

#include <App.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

namespace solis::web {

struct PerSocketData {
    uint64_t client_id = 0;
};

class DashboardServer {
 public:
    DashboardServer(std::shared_ptr<Pipeline> pipeline, uint16_t port = 9001);
    ~DashboardServer();

    DashboardServer(const DashboardServer&) = delete;
    DashboardServer& operator=(const DashboardServer&) = delete;

    [[nodiscard]] Result start();
    void                 stop();
    void                 broadcast_topology();

 private:
    void run_event_loop();
    void run_telemetry_loop();
    void handle_ws_command(uWS::WebSocket<false, true, PerSocketData>* ws, std::string_view raw_json);

    std::string        serialize_elements_schema() const;
    static std::string serialize_bus_message(const Message& msg);
    static bool        parse_state(std::string_view state_str, State& out_state) noexcept;

    std::shared_ptr<Pipeline> _pipeline;
    uint16_t                  _port{9001};

    uWS::Loop*          _loop{nullptr};
    uWS::App*           _app{nullptr};
    us_listen_socket_t* _listen_socket{nullptr};

    std::thread       _net_thread;
    std::thread       _stats_thread;
    std::atomic<bool> _running{false};
    uint64_t          _bus_watch_id{0};
};

}  // namespace solis::web
