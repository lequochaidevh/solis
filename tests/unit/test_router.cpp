#include <gtest/gtest.h>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "core/plugin_manager.hpp"

namespace fs = std::filesystem;

namespace {

// Helper sink element that captures received packets for verification
class CaptureSinkElement : public solis::Element {
 public:
    explicit CaptureSinkElement(std::string name) : solis::Element(std::move(name)) {
        auto sink = std::make_shared<solis::SinkPad>("sink", solis::TypeDescriptor("any"), this,
                                                     [this](const solis::PacketPtr& pkt) {
                                                         if (pkt) {
                                                             _received.push_back(pkt);
                                                         }
                                                     });
        add_sink_pad(sink);
    }

    const std::vector<solis::PacketPtr>& received() const noexcept { return _received; }

 private:
    std::vector<solis::PacketPtr> _received;
};

// Helper source element that pushes test packets downstream
class ManualSrcElement : public solis::Element {
 public:
    explicit ManualSrcElement(std::string name) : solis::Element(std::move(name)) {
        _src = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this);
        add_src_pad(_src);
    }

    void emit(const solis::PacketPtr& pkt) {
        if (_src && pkt) {
            _src->push(pkt);
        }
    }

 private:
    std::shared_ptr<solis::SrcPad> _src;
};

solis::PacketPtr make_topic_packet(const std::string& topic, int seq) {
    auto payload = std::make_shared<int>(seq);
    return solis::Packet::make<int>(payload, topic);
}

}  // namespace

class RouterPluginTest : public ::testing::Test {
 protected:
    void SetUp() override {
        if (!fs::exists(SOLIS_TEST_PLUGIN_DIR)) {
            GTEST_SKIP() << "Plugin directory not found: " << SOLIS_TEST_PLUGIN_DIR;
        }
        solis::PluginManager::instance().scan_directory(SOLIS_TEST_PLUGIN_DIR);

        _bus    = std::make_shared<solis::Bus>();
        _router = solis::PluginManager::instance().create_element("router", "test_router");
        if (!_router) {
            GTEST_SKIP() << "Plugin 'router' not available in " << SOLIS_TEST_PLUGIN_DIR;
        }
        _router->set_bus(_bus);
    }

    void TearDown() override {
        if (_router) {
            GTEST_SKIP() << solis::result_to_string(_router->set_state(solis::State::SOLIS_NULL));
        }
    }

    solis::BusPtr                   _bus;
    std::shared_ptr<solis::Element> _router;
};

// Regression test: default constructor must not trigger Result::UnknownKey
TEST_F(RouterPluginTest, DefaultConstructionHasNoResult) {
    EXPECT_EQ(_router->set_state(solis::State::SOLIS_READY), solis::Result::Ok);
    EXPECT_EQ(_bus->pop(solis::MessageType::ERROR), nullptr);
}

// Typo in property key must post an ERROR and block transition to SOLIS_READY
TEST_F(RouterPluginTest, RejectUnknownPropertyAndBlockStart) {
    EXPECT_EQ(_router->set_property("route", "sensor.imu:src_0"), solis::Result::UnknownKey);

    EXPECT_EQ(_router->set_state(solis::State::SOLIS_READY), solis::Result::InvalidConfig);

    auto err_msg = _bus->pop(solis::MessageType::ERROR);
    ASSERT_NE(err_msg, nullptr);
    EXPECT_EQ(err_msg->source_name, "test_router");
}

// Verify topic-based routing dispatches packets to matching requested SrcPads
TEST_F(RouterPluginTest, RoutesTopicPayloadsToMatchingSrcPads) {
    EXPECT_EQ(_router->set_property("routes", "sensor.imu:src_0; sensor.pose:src_1"), solis::Result::Ok);

    ManualSrcElement   upstream("upstream");
    CaptureSinkElement imu_sink("imu_sink");
    CaptureSinkElement pose_sink("pose_sink");

    auto router_sink = _router->request_sink_pad("sink");
    auto src_0       = _router->request_src_pad("src");
    auto src_1       = _router->request_src_pad("src");
    ASSERT_NE(router_sink, nullptr);
    ASSERT_NE(src_0, nullptr);
    ASSERT_NE(src_1, nullptr);

    ASSERT_TRUE(upstream.link_to(*_router, "src", router_sink->name()) == solis::Result::Ok);
    ASSERT_TRUE(_router->link_to(imu_sink, src_0->name(), "sink") == solis::Result::Ok);
    ASSERT_TRUE(_router->link_to(pose_sink, src_1->name(), "sink") == solis::Result::Ok);

    ASSERT_TRUE(upstream.set_state(solis::State::SOLIS_PLAYING) == solis::Result::Ok);
    ASSERT_TRUE(_router->set_state(solis::State::SOLIS_PLAYING) == solis::Result::Ok);
    ASSERT_TRUE(imu_sink.set_state(solis::State::SOLIS_PLAYING) == solis::Result::Ok);
    ASSERT_TRUE(pose_sink.set_state(solis::State::SOLIS_PLAYING) == solis::Result::Ok);

    upstream.emit(make_topic_packet("sensor.imu", 10));
    upstream.emit(make_topic_packet("sensor.pose", 20));
    upstream.emit(make_topic_packet("sensor.imu", 11));

    ASSERT_EQ(imu_sink.received().size(), 2u);
    EXPECT_EQ(imu_sink.received()[0]->type().name, "sensor.imu");
    EXPECT_EQ(*imu_sink.received()[0]->get<int>(), 10);
    EXPECT_EQ(*imu_sink.received()[1]->get<int>(), 11);

    ASSERT_EQ(pose_sink.received().size(), 1u);
    EXPECT_EQ(pose_sink.received()[0]->type().name, "sensor.pose");
    EXPECT_EQ(*pose_sink.received()[0]->get<int>(), 20);
}

// Unmatched topics must be dropped safely without leaking across branches or crashing
TEST_F(RouterPluginTest, UnmatchedTopicIsDroppedCleanly) {
    EXPECT_EQ(_router->set_property("routes", "sensor.imu:src_0"), solis::Result::Ok);

    ManualSrcElement   upstream("upstream");
    CaptureSinkElement imu_sink("imu_sink");

    auto router_sink = _router->request_sink_pad("sink");
    auto src_0       = _router->request_src_pad("src");
    ASSERT_NE(router_sink, nullptr);
    ASSERT_NE(src_0, nullptr);

    ASSERT_TRUE(upstream.link_to(*_router, "src", router_sink->name()) == solis::Result::Ok);
    ASSERT_TRUE(_router->link_to(imu_sink, src_0->name(), "sink") == solis::Result::Ok);

    ASSERT_TRUE(upstream.set_state(solis::State::SOLIS_PLAYING) == solis::Result::Ok);
    ASSERT_TRUE(_router->set_state(solis::State::SOLIS_PLAYING) == solis::Result::Ok);
    ASSERT_TRUE(imu_sink.set_state(solis::State::SOLIS_PLAYING) == solis::Result::Ok);

    upstream.emit(make_topic_packet("sensor.unregistered", 99));

    EXPECT_TRUE(imu_sink.received().empty());
}
