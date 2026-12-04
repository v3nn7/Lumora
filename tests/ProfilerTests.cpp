#include "core/Profiler.hpp"

#include <gtest/gtest.h>

#include <thread>

using namespace lumora::profiler;

namespace {

TEST(ProfilerTest, DisabledByDefaultAndRecordsWhenEnabled) {
    auto& prof = CpuProfiler::instance();
    prof.reset();
    prof.setEnabled(false);

    {
        LUMORA_PROFILE_ZONE_NAMED("IgnoredZone");
    }
    EXPECT_TRUE(prof.recentZones().empty());

    prof.setEnabled(true);
    {
        LUMORA_PROFILE_ZONE_NAMED("ActiveZone");
        LUMORA_PROFILE_PLOT("DrawCalls", 42);
    }
    LUMORA_PROFILE_FRAME();

    const auto zones = prof.recentZones();
    ASSERT_FALSE(zones.empty());
    EXPECT_EQ(zones.back().name, "ActiveZone");
    EXPECT_GE(zones.back().durationMs, 0.0);
    EXPECT_DOUBLE_EQ(prof.lastPlotValue("DrawCalls"), 42.0);
    EXPECT_GE(prof.frameCount(), 1u);

    const auto summary = prof.lastFrame();
    ASSERT_FALSE(summary.zones.empty());
    EXPECT_EQ(summary.zones.back().name, "ActiveZone");

    prof.setEnabled(false);
    prof.reset();
}

TEST(ProfilerTest, NestedZonesAndFrameReset) {
    auto& prof = CpuProfiler::instance();
    prof.reset();
    prof.setEnabled(true);

    {
        LUMORA_PROFILE_ZONE_NAMED("Outer");
        {
            LUMORA_PROFILE_ZONE_COLOR("Inner", 0xFF00AA);
        }
    }
    LUMORA_PROFILE_FRAME_NAMED("MainLoop");

    const auto summary = prof.lastFrame();
    ASSERT_EQ(summary.zones.size(), 2u);
    EXPECT_EQ(summary.zones[0].name, "Inner");
    EXPECT_EQ(summary.zones[1].name, "Outer");

    prof.setEnabled(false);
    prof.reset();
}

} // namespace
