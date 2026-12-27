#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <vector>

#include "core/packet.hpp"

namespace {

struct TelemetryFrame {
    int    id    = 0;
    double value = 0.0;
};

}  // namespace

TEST(PacketTest, ZeroCopyAndCopyOnWriteIsolation) {
    auto raw  = std::make_shared<TelemetryFrame>(TelemetryFrame{1, 42.5});
    auto pkt1 = solis::Packet::make<TelemetryFrame>(raw, "sensor.temp");
    ASSERT_NE(pkt1, nullptr);

    // Clone shell (simulating tee fan-out): payload refcount > 1
    auto pkt2 = pkt1->shallow_clone();
    ASSERT_NE(pkt2, nullptr);

    // Mutating pkt2 via make_writable must trigger CoW without affecting pkt1
    auto writable2 = solis::Packet::make_writable<TelemetryFrame>(pkt2);
    ASSERT_NE(writable2, nullptr);
    writable2->value = 99.9;

    auto view1 = pkt1->get<TelemetryFrame>();
    auto view2 = pkt2->get<TelemetryFrame>();
    ASSERT_NE(view1, nullptr);
    ASSERT_NE(view2, nullptr);
    EXPECT_DOUBLE_EQ(view1->value, 42.5);
    EXPECT_DOUBLE_EQ(view2->value, 99.9);
}

TEST(PacketTest, BranchIsolatedMetadata) {
    auto raw  = std::make_shared<int>(10);
    auto base = solis::Packet::make<int>(raw, "int.val");
    base->set_meta(std::make_shared<std::string>("uart0"), "origin");

    auto branch_a = base->shallow_clone();
    auto branch_b = base->shallow_clone();

    branch_a->set_meta(std::make_shared<std::string>("cloud"), "route");
    branch_b->set_meta(std::make_shared<std::string>("local_db"), "route");

    auto meta_a = branch_a->get_meta<std::string>("route");
    auto meta_b = branch_b->get_meta<std::string>("route");
    ASSERT_NE(meta_a, nullptr);
    ASSERT_NE(meta_b, nullptr);
    EXPECT_EQ(*meta_a, "cloud");
    EXPECT_EQ(*meta_b, "local_db");
    ASSERT_EQ(base->get_meta<std::string>("route"), nullptr);
}
