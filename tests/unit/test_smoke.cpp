#include <gtest/gtest.h>
#include <yoga/Yoga.h>

#include "core/version.hpp"

TEST(SmokeTest, CoreVersionMatchesBuildVersion) {
    EXPECT_EQ(harbour::CoreVersion(), HARBOUR_VERSION_STRING);
    EXPECT_EQ(harbour::CoreVersion(), "0.0.1");
}

TEST(SmokeTest, YogaLayoutComputesNodeWidth) {
    YGNodeRef root = YGNodeNew();
    YGNodeStyleSetWidth(root, 100.0F);
    YGNodeStyleSetHeight(root, 50.0F);
    YGNodeCalculateLayout(root, YGUndefined, YGUndefined, YGDirectionLTR);
    EXPECT_FLOAT_EQ(YGNodeLayoutGetWidth(root), 100.0F);
    EXPECT_FLOAT_EQ(YGNodeLayoutGetHeight(root), 50.0F);
    YGNodeFree(root);
}
