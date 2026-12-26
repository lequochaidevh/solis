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
        "timersrc name=sensor interval_ms=100 ! throttle name=lim max_fps=2 ! consolesink name=out");
    ASSERT_NE(pipe, nullptr);

    // Must fail before READY because interval_ms and max_fps are typos (should be interval-ms and max-fps)
    EXPECT_FALSE(pipe->set_state(solis::State::SOLIS_READY));
}

TEST_F(PluginIntegrationTest, ValidPluginPipelineStartsAndStopsCleanly) {
    if (!fs::exists(SOLIS_TEST_PLUGIN_DIR)) {
        GTEST_SKIP() << "Plugin directory not found: " << SOLIS_TEST_PLUGIN_DIR;
    }

    auto pipe = solis::Pipeline::parse_launch(
        "timersrc name=sensor interval-ms=50 message=\"PING\" ! throttle name=lim max-fps=20 ! consolesink name=out");
    ASSERT_NE(pipe, nullptr);

    EXPECT_TRUE(pipe->set_state(solis::State::SOLIS_READY));
    EXPECT_TRUE(pipe->set_state(solis::State::SOLIS_PLAYING));
    EXPECT_TRUE(pipe->set_state(solis::State::SOLIS_NULL));
}
