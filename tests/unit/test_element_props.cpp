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
    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "interval-ms") {
            try {
                size_t idx = 0;
                int    v   = std::stoi(value, &idx);
                if (idx != value.size() || v <= 0) {
                    return solis::Result::InvalidValue;
                }
                _interval_ms = v;
                return solis::Result::Ok;
            } catch (...) {
                return solis::Result::InvalidValue;
            }
        }
        return solis::Result::UnknownKey;
    }

    solis::Result on_state_change(solis::State /*old_state*/, solis::State new_state) override {
        if (new_state == solis::State::SOLIS_READY) {
            _started = true;
        }
        return solis::Result::Ok;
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

    EXPECT_EQ(elem.set_property("interval-ms", "250"), solis::Result::Ok);
    EXPECT_EQ(elem.interval_ms(), 250);
    EXPECT_EQ(elem.set_state(solis::State::SOLIS_READY), solis::Result::Ok);
    EXPECT_TRUE(elem.started());
    EXPECT_EQ(bus->pop(), nullptr);
}

TEST(ElementPropertyTest, UnknownKeyPostsErrorAndBlocksReady) {
    auto              bus = std::make_shared<solis::Bus>();
    MockSensorElement elem("sensor_bad_key");
    elem.set_bus(bus);

    // Typo: interval_ms instead of interval-ms
    EXPECT_EQ(elem.set_property("interval_ms", "100"), solis::Result::UnknownKey);

    EXPECT_EQ(elem.set_state(solis::State::SOLIS_READY), solis::Result::InvalidConfig);
    EXPECT_FALSE(elem.started());

    auto msg = bus->pop(solis::MessageType::ANY);
    ASSERT_NE(msg.get(), nullptr);
    EXPECT_EQ(msg->type, solis::MessageType::ERROR);
    EXPECT_EQ(msg->source_name, "sensor_bad_key");
    EXPECT_EQ(msg->code, static_cast<int>(solis::Result::UnknownKey));
}

TEST(ElementPropertyTest, InvalidValuePostsErrorAndBlocksReady) {
    auto              bus = std::make_shared<solis::Bus>();
    MockSensorElement elem("sensor_bad_val");
    elem.set_bus(bus);

    EXPECT_EQ(elem.set_property("interval-ms", "-50"), solis::Result::InvalidValue);

    EXPECT_EQ(elem.set_state(solis::State::SOLIS_READY), solis::Result::InvalidConfig);
    EXPECT_FALSE(elem.started());

    auto msg = bus->pop();
    ASSERT_NE(msg, nullptr);
    EXPECT_EQ(msg->type, solis::MessageType::ERROR);
    EXPECT_EQ(msg->source_name, "sensor_bad_val");
    EXPECT_EQ(msg->code, static_cast<int>(solis::Result::InvalidValue));
}

TEST(ElementPropertyTest, InitErrorInNullCannotBeCleared) {
    auto              bus = std::make_shared<solis::Bus>();
    MockSensorElement elem("sensor_init_err");
    elem.set_bus(bus);

    // Invalid property during initial setup (SOLIS_NULL)
    EXPECT_EQ(elem.set_property("interval_ms", "100"), solis::Result::UnknownKey);

    // Must block transition to READY and refuse clearing in SOLIS_NULL
    EXPECT_EQ(elem.set_state(solis::State::SOLIS_READY), solis::Result::InvalidConfig);

    EXPECT_EQ(elem.acknowledge_property_error(), solis::Result::NotReady);
    EXPECT_EQ(elem.set_state(solis::State::SOLIS_READY), solis::Result::InvalidConfig);
    EXPECT_FALSE(elem.started());
}

TEST(ElementPropertyTest, RuntimeErrorAfterReadyCanBeClearedAndResumed) {
    auto              bus = std::make_shared<solis::Bus>();
    MockSensorElement elem("sensor_runtime_err");
    elem.set_bus(bus);

    // Valid startup -> READY -> PLAYING
    EXPECT_EQ(elem.set_property("interval-ms", "100"), solis::Result::Ok);
    EXPECT_EQ(elem.set_state(solis::State::SOLIS_READY), solis::Result::Ok);
    EXPECT_EQ(elem.set_state(solis::State::SOLIS_PLAYING), solis::Result::Ok);

    // Hot-reload invalid property while running
    EXPECT_EQ(elem.set_property("interval-ms", "-10"), solis::Result::InvalidValue);
    EXPECT_EQ(elem.interval_ms(), 100);  // Previous valid value preserved

    // Downward transition to PAUSED still succeeds
    EXPECT_EQ(elem.set_state(solis::State::SOLIS_READY), solis::Result::InvalidConfig);
    auto watch_id = bus->add_watch(
        [](const solis::MessagePtr& msg) -> bool {
            if (!msg) return true;
            // solis::LogConfig::instance().print_bus_message(*msg);
            return true;  // Keep watch active
        },
        solis::MessageType::ANY);

    // Upward transition to PLAYING is blocked until error is acknowledged
    EXPECT_EQ(elem.set_state(solis::State::SOLIS_PLAYING), solis::Result::InvalidConfig);

    // Clear error state (allowed since _state != SOLIS_NULL) and resume PLAYING
    EXPECT_EQ(elem.acknowledge_property_error(), solis::Result::Ok);
    EXPECT_EQ(elem.set_state(solis::State::SOLIS_PLAYING), solis::Result::Ok);
    bus->remove_watch(watch_id);
}