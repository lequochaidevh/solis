#include <gtest/gtest.h>
#include <atomic>
#include <memory>
#include <vector>

#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/pipeline.hpp"

namespace {

class FailingPropElement : public solis::Element {
 public:
    explicit FailingPropElement(std::string name) : solis::Element(std::move(name)) {}

 protected:
    solis::Result on_property_changed(const std::string& /*key*/, const std::string& /*value*/) override {
        return solis::Result::UnknownKey;
    }
};

}  // namespace

TEST(PipelineBusTest, WatchCapturesErrorsFromMultipleElements) {
    solis::Pipeline pipe("test_pipe");
    auto            bus = pipe.get_bus();
    ASSERT_NE(bus, nullptr);

    std::vector<std::string> error_sources;
    auto                     watch_id = bus->add_watch(
        [&](const solis::MessagePtr& msg) -> bool {
            if (msg && msg->type == solis::MessageType::ERROR) {
                error_sources.push_back(msg->source_name);
            }
            return true;  // Keep active to capture ALL errors
        },
        solis::MessageType::ANY);

    auto e1 = std::make_shared<FailingPropElement>("elem_alpha");
    auto e2 = std::make_shared<FailingPropElement>("elem_beta");

    pipe.add_element(e1);
    pipe.add_element(e2);

    EXPECT_EQ(e1->set_property("bad_prop_1", "1"), solis::Result::UnknownKey);
    EXPECT_EQ(e2->set_property("bad_prop_2", "2"), solis::Result::UnknownKey);

    EXPECT_EQ(error_sources.size(), 2u);
    EXPECT_EQ(pipe.set_state(solis::State::SOLIS_READY), solis::Result::InvalidConfig);
    EXPECT_EQ(error_sources.size(), 3u);
    EXPECT_EQ(error_sources[0], "elem_alpha");
    EXPECT_EQ(error_sources[1], "elem_beta");
}
