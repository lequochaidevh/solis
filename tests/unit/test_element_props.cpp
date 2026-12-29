#include <gtest/gtest.h>
#include <string>

#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/pipeline.hpp"

namespace {

class MockSensorElement : public solis::Element {
 public:
    explicit MockSensorElement(std::string name) : solis::Element(std::move(name)) {}

    int  interval_ms() const noexcept { return _interval_ms; }
    bool started() const noexcept { return _started; }

 protected:
    solis::PropertyError on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "interval-ms") {
            try {
                size_t idx = 0;
                int    v   = std::stoi(value, &idx);
                if (idx != value.size() || v <= 0) {
                    return solis::PropertyError::InvalidValue;
                }
                _interval_ms = v;
                return solis::PropertyError::Success;
            } catch (...) {
                return solis::PropertyError::InvalidValue;
            }
        }
        return solis::PropertyError::UnkownKey;
    }

    bool on_state_change(solis::State /*old_state*/, solis::State new_state) override {
        if (new_state == solis::State::SOLIS_READY) {
            _started = true;
        }
        return true;
    }

 private:
    int  _interval_ms = 1000;
    bool _started     = false;
};

}  // namespace

TEST(ElementPropertyTest, ValidPropertyAllowsStart) {
    auto              bus = std::make_shared<solis::Bus>();
    MockSensorElement elem("sensor0");
    elem.set_bus(bus);

    elem.set_property("interval-ms", "250");
    EXPECT_EQ(elem.interval_ms(), 250);
    EXPECT_TRUE(elem.set_state(solis::State::SOLIS_READY));
    EXPECT_TRUE(elem.started());
    EXPECT_EQ(bus->pop(), nullptr);
}

TEST(ElementPropertyTest, UnknownKeyPostsErrorAndBlocksReady) {
    auto              bus = std::make_shared<solis::Bus>();
    MockSensorElement elem("sensor_bad_key");
    elem.set_bus(bus);

    // Typo: interval_ms instead of interval-ms
    elem.set_property("interval_ms", "100");

    EXPECT_FALSE(elem.set_state(solis::State::SOLIS_READY));
    EXPECT_FALSE(elem.started());

    auto msg = bus->pop(solis::MessageType::ANY);
    ASSERT_NE(msg.get(), nullptr);
    EXPECT_EQ(msg->type, solis::MessageType::ERROR);
    EXPECT_EQ(msg->source_name, "sensor_bad_key");
    EXPECT_EQ(msg->code, static_cast<int>(solis::PropertyError::UnkownKey));
}

TEST(ElementPropertyTest, InvalidValuePostsErrorAndBlocksReady) {
    auto              bus = std::make_shared<solis::Bus>();
    MockSensorElement elem("sensor_bad_val");
    elem.set_bus(bus);

    elem.set_property("interval-ms", "-50");

    EXPECT_FALSE(elem.set_state(solis::State::SOLIS_READY));
    EXPECT_FALSE(elem.started());

    auto msg = bus->pop();
    ASSERT_NE(msg, nullptr);
    EXPECT_EQ(msg->type, solis::MessageType::ERROR);
    EXPECT_EQ(msg->source_name, "sensor_bad_val");
    EXPECT_EQ(msg->code, static_cast<int>(solis::PropertyError::InvalidValue));
}

TEST(ElementPropertyTest, InitErrorInNullCannotBeCleared) {
    auto              bus = std::make_shared<solis::Bus>();
    MockSensorElement elem("sensor_init_err");
    elem.set_bus(bus);

    // Invalid property during initial setup (SOLIS_NULL)
    elem.set_property("interval_ms", "100");

    // Must block transition to READY and refuse clearing in SOLIS_NULL
    EXPECT_FALSE(elem.set_state(solis::State::SOLIS_READY));
    EXPECT_FALSE(elem.acknowledge_property_error());
    EXPECT_FALSE(elem.set_state(solis::State::SOLIS_READY));
    EXPECT_FALSE(elem.started());
}

TEST(ElementPropertyTest, RuntimeErrorAfterReadyCanBeClearedAndResumed) {
    auto              bus = std::make_shared<solis::Bus>();
    MockSensorElement elem("sensor_runtime_err");
    elem.set_bus(bus);

    // Valid startup -> READY -> PLAYING
    elem.set_property("interval-ms", "100");
    ASSERT_TRUE(elem.set_state(solis::State::SOLIS_READY));
    ASSERT_TRUE(elem.set_state(solis::State::SOLIS_PLAYING));

    // Hot-reload invalid property while running
    elem.set_property("interval-ms", "-10");
    EXPECT_EQ(elem.interval_ms(), 100);  // Previous valid value preserved

    auto watch_id = bus->add_watch(
        [](const solis::MessagePtr& msg) -> bool {
            if (!msg) return true;
            solis::LogConfig::instance().print_bus_message(*msg);
            return true;  // Keep watch active
        },
        solis::MessageType::ANY);

    // Downward transition to PAUSED still succeeds
    EXPECT_TRUE(elem.set_state(solis::State::SOLIS_NULL));

    // Upward transition to PLAYING is blocked until error is acknowledged
    EXPECT_FALSE(elem.set_state(solis::State::SOLIS_PLAYING));

    // Clear error state (allowed since _state != SOLIS_NULL) and resume PLAYING
    EXPECT_TRUE(elem.acknowledge_property_error());
    EXPECT_TRUE(elem.set_state(solis::State::SOLIS_PLAYING));
    bus->remove_watch(watch_id);
}