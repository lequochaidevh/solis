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

    // Zero-copy read-only view on pkt1 (no atomic ref-count increment, no payload copy)
    const auto* view1 = pkt1->view<TelemetryFrame>();
    ASSERT_NE(view1, nullptr);
    EXPECT_DOUBLE_EQ(view1->value, 42.5);

    // Zero-copy Scatter-Gather slice chaining (0 bytes of base payload copied)
    auto base_pkt =
        solis::Packet::make_sliced(solis::BufferSlice::from_string("PAYLOAD"), solis::TypeDescriptor("text/plain"));
    auto branch_pkt = base_pkt->shallow_clone();
    branch_pkt->prepend_slice(solis::BufferSlice::from_string("[HDR]"));
    branch_pkt->append_slice(solis::BufferSlice::from_string("[CRC]"));

    EXPECT_EQ(base_pkt->total_slice_bytes(), 7u);                       // Original untouched ("PAYLOAD")
    EXPECT_EQ(branch_pkt->total_slice_bytes(), 17u);                    // 5 + 7 + 5 without copying "PAYLOAD"
    EXPECT_EQ(branch_pkt->slices()[1].ptr, base_pkt->slices()[0].ptr);  // Same heap address!
}

TEST(PacketTest, BranchIsolatedMetadata) {
    auto raw  = std::make_shared<int>(10);
    auto base = solis::Packet::make<int>(raw, "int.val");
    base->append_meta(std::make_shared<std::string>("uart0"), "origin");

    auto branch_a = base->shallow_clone();
    auto branch_b = base->shallow_clone();

    branch_a->append_meta(std::make_shared<std::string>("cloud"), "route");
    branch_b->append_meta(std::make_shared<std::string>("local_db"), "route");

    auto meta_a = branch_a->get_meta<std::string>("route");
    auto meta_b = branch_b->get_meta<std::string>("route");
    ASSERT_NE(meta_a, nullptr);
    ASSERT_NE(meta_b, nullptr);
    EXPECT_EQ(*meta_a, "cloud");
    EXPECT_EQ(*meta_b, "local_db");
    ASSERT_EQ(base->get_meta<std::string>("route"), nullptr);
}
