#include <gtest/gtest.h>
#include <filesystem>
#include <string>

#include "core/pipeline.hpp"
#include "core/plugin_manager.hpp"

namespace fs = std::filesystem;

class PluginIntegrationTest : public ::testing::Test {
 protected:
    void SetUp() override {
        if (fs::exists(SOLIS_TEST_PLUGIN_DIR)) {
            solis::PluginManager::instance().scan_directory(SOLIS_TEST_PLUGIN_DIR);
        }
    }
};

TEST_F(PluginIntegrationTest, RejectInvalidPluginPropertyInLaunchString) {
    if (!fs::exists(SOLIS_TEST_PLUGIN_DIR)) {
        GTEST_SKIP() << "Plugin directory not found: " << SOLIS_TEST_PLUGIN_DIR;
    }

    auto pipe = solis::Pipeline::parse_launch(
        "timersrc name=sensor interval_ms=100 ! throttle name=lim max_fps=2 ! consolesink name=out", nullptr, false);
    ASSERT_NE(pipe, nullptr);

    auto bus = pipe->get_bus();
    ASSERT_NE(bus, nullptr);

    // Drain all messages queued during parse_launch()
    std::vector<solis::Message> error_msgs;
    while (auto msg = bus->pop()) {
        if (msg->type == solis::MessageType::ERROR) {
            error_msgs.push_back(std::move(*msg));
        }
    }

    ASSERT_EQ(error_msgs.size(), 2u);

    // Must fail before READY because interval_ms and max_fps are typos (should be interval-ms and max-fps)
    EXPECT_EQ(pipe->set_state(solis::State::SOLIS_READY), solis::Result::InvalidConfig);
}

TEST_F(PluginIntegrationTest, ValidPluginPipelineStartsAndStopsCleanly) {
    if (!fs::exists(SOLIS_TEST_PLUGIN_DIR)) {
        GTEST_SKIP() << "Plugin directory not found: " << SOLIS_TEST_PLUGIN_DIR;
    }

    auto pipe = solis::Pipeline::parse_launch(
        "timersrc name=sensor interval-ms=50 message=\"PING\" ! throttle name=lim max-fps=20 ! consolesink name=out");
    ASSERT_NE(pipe, nullptr);

    EXPECT_EQ(pipe->set_state(solis::State::SOLIS_READY), solis::Result::Ok);
    EXPECT_EQ(pipe->set_state(solis::State::SOLIS_PLAYING), solis::Result::Ok);
    EXPECT_EQ(pipe->set_state(solis::State::SOLIS_NULL), solis::Result::Ok);
}
