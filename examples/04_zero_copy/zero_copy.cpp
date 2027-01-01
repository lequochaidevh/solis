#include "solis.hpp"

#include "../print_color.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

std::atomic<bool> g_quit{false};

void signal_handler(int) { g_quit = true; }

// ============================================================================
// Domain Binary Structs (Zero-Copy Payloads & Metadata)
// ============================================================================

struct ImuData {
    uint64_t seq{0};
    double   accel_x{0.0};
    double   accel_y{0.0};
    double   accel_z{9.81};
    double   gyro_z{0.0};
    bool     calibrated{false};
};

struct PoseData {
    uint64_t seq{0};
    double   x{0.0};
    double   y{0.0};
    double   yaw_rad{0.0};
};

struct StageTag {
    std::string stage_name;
    uint64_t    timestamp_ns{0};
};

uint64_t now_ns() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
}

// ============================================================================
// Custom In-Process Source & Sink Elements for Binary Structs
// ============================================================================

// Produces alternating "sensor.imu" and "sensor.pose" binary struct packets
class SensorRigSrc : public solis::Element {
 public:
    explicit SensorRigSrc(std::string name) : Element(std::move(name)) {
        auto src = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("sensor.*"), this);
        add_src_pad(src);
    }

    ~SensorRigSrc() override { (void*)set_state(solis::State::SOLIS_NULL); }

 protected:
    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "interval-ms") {
            _interval_ms = std::stoi(value);
            return solis::Result::Ok;
        }
        return solis::Result::UnknownKey;
    }

    solis::Result on_state_change(solis::State old_s, solis::State new_s) override {
        (void)old_s;
        if (new_s == solis::State::SOLIS_PLAYING && !_running) {
            _running = true;
            _worker  = std::thread([this]() {
                auto     src = get_src_pad("src");
                uint64_t seq = 0;

                while (_running) {
                    const uint64_t ts = now_ns();

                    // 1. Emit ImuData ("sensor.imu")
                    auto imu     = std::make_shared<ImuData>();
                    imu->seq     = seq;
                    imu->accel_x = 0.15 * std::sin(static_cast<double>(seq) * 0.2);
                    imu->accel_y = -0.05;
                    imu->accel_z = 9.81;
                    imu->gyro_z  = 0.02 * static_cast<double>(seq % 10);

                    auto imu_pkt = solis::Packet::make<ImuData>(imu, "sensor.imu");
                    imu_pkt->append_meta(std::make_shared<StageTag>(StageTag{"sensor_rig", imu_pkt->timestamp_ns()}));
                    if (src) src->push(imu_pkt);

                    // 2. Emit PoseData ("sensor.pose") every 2nd tick
                    if (seq % 2 == 0) {
                        auto pose     = std::make_shared<PoseData>();
                        pose->seq     = seq;
                        pose->x       = 0.5 * static_cast<double>(seq);
                        pose->y       = 0.1 * static_cast<double>(seq);
                        pose->yaw_rad = 0.05 * static_cast<double>(seq);

                        auto pose_pkt = solis::Packet::make<PoseData>(pose, "sensor.pose");
                        pose_pkt->append_meta(
                            std::make_shared<StageTag>(StageTag{"sensor_rig", pose_pkt->timestamp_ns()}));
                        if (src) src->push(pose_pkt);
                    }
                    ++seq;
                    std::this_thread::sleep_for(std::chrono::milliseconds(_interval_ms));
                }
            });
        } else if (new_s < solis::State::SOLIS_PLAYING && _running) {
            _running = false;
            if (_worker.joinable()) _worker.join();
        }
        return solis::Result::Ok;
    }

 private:
    int               _interval_ms{300};
    std::atomic<bool> _running{false};
    std::thread       _worker;
};

// Produces calibrated ImuData packet without mutating shared upstream payload
struct ImuCalibrationDelta {
    double bias_ax{0.012};
    double gravity_az{-9.81};
    bool   calibrated{true};
};

// Zero-copy ImuCalibrator: preserves upstream ImuData untouched and attaches calibration delta
class ImuCalibrator : public solis::Element {
 public:
    explicit ImuCalibrator(std::string name) : Element(std::move(name)) {
        auto src = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("sensor.imu"), this);
        add_src_pad(src);

        auto sink = std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("sensor.imu"), this, [this, src](const solis::PacketPtr& in_pkt) {
                if (!in_pkt || !in_pkt->view<ImuData>()) {
                    return;
                }

                // Shallow-clone Packet shell (0 bytes of ImuData copied)
                auto out_pkt = in_pkt->shallow_clone();
                out_pkt->append_meta(std::make_shared<ImuCalibrationDelta>(ImuCalibrationDelta{0.012, -9.81, true}));
                out_pkt->append_meta(std::make_shared<StageTag>(StageTag{"imu_calibrator", now_ns()}));

                if (src) {
                    src->push(out_pkt);
                }
            });
        add_sink_pad(sink);
    }
};

// Typed sink inspecting both binary payload and ordered metadata trace
class TelemetrySink : public solis::Element {
 public:
    explicit TelemetrySink(std::string name) : Element(std::move(name)) {
        auto sink = std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("sensor.*"), this, [this](const solis::PacketPtr& in_pkt) {
                if (!in_pkt) return;

                // Shallow-clone Packet shell so metadata trace stays isolated per branch (0-copy payload)
                auto pkt = in_pkt->shallow_clone();
                pkt->append_meta(std::make_shared<StageTag>(StageTag{_name, now_ns()}));

                const auto&        type_name = pkt->type().name;
                std::ostringstream oss;
                oss << std::fixed;

                if (type_name == "sensor.imu") {
                    const auto* imu = pkt->view<ImuData>();
                    if (!imu) return;

                    double ax     = imu->accel_x;
                    double az     = imu->accel_z;
                    bool   is_cal = imu->calibrated;

                    // Apply zero-copy calibration delta if attached by ImuCalibrator
                    if (auto cal = pkt->get_meta<ImuCalibrationDelta>()) {
                        ax += cal->bias_ax;
                        az += cal->gravity_az;
                        is_cal = cal->calibrated;
                    }

                    const auto  traces = pkt->get_all_meta<StageTag>();
                    std::string trace_str;
                    for (size_t i = 0; i < traces.size(); ++i) {
                        if (i > 0) trace_str += " -> ";
                        trace_str += traces[i]->stage_name;
                    }

                    oss << std::setprecision(3) << "[" << std::left << std::setw(13) << _name
                        << "] IMU  seq=" << imu->seq << " calibrated=" << (is_cal ? "YES" : "NO ") << " ax=" << ax
                        << " az=" << az << " | trace: [" << trace_str << "]\n";
                } else if (type_name == "sensor.pose") {
                    const auto* pose = pkt->view<PoseData>();
                    if (!pose) return;

                    oss << std::setprecision(2) << "[" << std::left << std::setw(13) << _name
                        << "] POSE seq=" << pose->seq << " x=" << pose->x << " y=" << pose->y
                        << " yaw=" << pose->yaw_rad << " rad\n";
                }

                {
                    static std::mutex           print_mtx;
                    std::lock_guard<std::mutex> lock(print_mtx);
                    std::cout << oss.str() << std::flush;
                }
            });
        add_sink_pad(sink);
    }
};

}  // namespace

int main() {
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    auto& pm = solis::PluginManager::instance();
    pm.load_default_paths();

    // Build pipeline combining custom in-process typed elements + core .so plugins (router, tee, queue)
    auto pipeline = std::make_shared<solis::Pipeline>("robotics_pipeline");

    auto sensor_src = std::make_shared<SensorRigSrc>("rig0");

    auto router = pm.create_element("router", "topic_router");
    auto tee    = pm.create_element("tee", "imu_tee");
    auto q_raw  = pm.create_element("queue", "q_raw");
    auto q_cal  = pm.create_element("queue", "q_cal");
    auto q_pose = pm.create_element("queue", "q_pose");

    if (!router || !tee || !q_raw || !q_cal || !q_pose) {
        std::cerr << "Error: Core plugins not found. Run from build directory or set SOLIS_PLUGIN_PATH.\n";
        return 1;
    }

    auto calibrator = std::make_shared<ImuCalibrator>("calibrator0");
    auto raw_sink   = std::make_shared<TelemetrySink>("raw_logger");
    auto cal_sink   = std::make_shared<TelemetrySink>("ctrl_loop");
    auto pose_sink  = std::make_shared<TelemetrySink>("nav_estimator");

    for (const auto& elem : std::vector<std::shared_ptr<solis::Element>>{sensor_src, router, tee, q_raw, q_cal, q_pose,
                                                                         calibrator, raw_sink, cal_sink, pose_sink}) {
        pipeline->add_element(elem);
    }

    // Link sensor_src -> router
    sensor_src->get_src_pad("src")->link(router->request_sink_pad("sink"));

    // Branch 0 (IMU): router.src_0 -> tee -> [q_raw -> raw_logger] & [q_cal -> calibrator -> ctrl_loop]
    router->request_src_pad("src")->link(tee->get_sink_pad("sink"));
    tee->request_src_pad("src")->link(q_raw->get_sink_pad("sink"));
    q_raw->get_src_pad("src")->link(raw_sink->get_sink_pad("sink"));

    tee->request_src_pad("src")->link(q_cal->get_sink_pad("sink"));
    q_cal->get_src_pad("src")->link(calibrator->get_sink_pad("sink"));
    calibrator->get_src_pad("src")->link(cal_sink->get_sink_pad("sink"));

    // Branch 1 (POSE): router.src_1 -> q_pose -> nav_estimator
    router->request_src_pad("src")->link(q_pose->get_sink_pad("sink"));
    q_pose->get_src_pad("src")->link(pose_sink->get_sink_pad("sink"));

    auto bus      = pipeline->get_bus();
    auto watch_id = bus->add_watch(
        [](const solis::MessagePtr& msg) -> bool {
            if (!msg) return true;
            solis::LogConfig::instance().print_bus_message(*msg);
            if (msg->type == solis::MessageType::ERROR || msg->type == solis::MessageType::EOS) {
                g_quit = true;
                return false;  // Unregister watch once terminal ERROR/EOS is received
            }
            return true;  // Keep watch active
        },
        solis::MessageType::ANY);

    std::cout << "Starting Binary Struct Pipeline (Press Ctrl+C to stop)...\n\n";

    const auto res = solis::chain(
        [&] {
            EXAMPLE_LOG("Set sensor src property ...");
            return sensor_src->set_property("interval-ms", "1000");
        },
        [&] {
            EXAMPLE_LOG("Set router property ...  Route \"sensor.imu\" -> src_0, \"sensor.pose\" -> src_1");
            return router->set_property("routes", "sensor.imu:src_0; sensor.pose:src_1");
        },
        [&] {
            EXAMPLE_LOG("Starting pipeline...");
            return pipeline->set_state(solis::State::SOLIS_PLAYING);
        },
        [&] {
            while (!g_quit) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            bus->remove_watch(watch_id);
            EXAMPLE_LOG("Stop pipeline...");
            return pipeline->set_state(solis::State::SOLIS_NULL);
        });

    return solis::report(res, "pipeline lifecycle") ? 0 : 1;
}
