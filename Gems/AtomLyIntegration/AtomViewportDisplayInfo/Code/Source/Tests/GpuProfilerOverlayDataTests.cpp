/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include "../GpuProfilerOverlayData.h"

#include <AzTest/AzTest.h>

namespace AZ::Render
{
    namespace
    {
        GpuProfilerPassData MakePass(
            AZStd::string path, AZStd::string name, AZStd::string parentName, int depth,
            bool isLeaf, bool enabled, double gpuMs)
        {
            return { AZStd::move(path), AZStd::move(name), AZStd::move(parentName), depth, isLeaf, enabled, gpuMs };
        }
    }

    TEST(GpuProfilerOverlayDataTests, GroupsAreSortedByTimeAndUseTotalPercent)
    {
        GpuProfilerOverlayData data;
        const AZStd::vector<GpuProfilerPassData> passes{
            MakePass("Root", "Root", "", 0, false, true, 10.0),
            MakePass("Root/Small", "Small", "Root", 1, false, true, 4.0),
            MakePass("Root/Large", "Large", "Root", 1, false, true, 6.0)
        };

        const GpuProfilerOverlaySnapshot snapshot = data.Update(passes, 10.0);

        ASSERT_TRUE(snapshot.timingAvailable);
        ASSERT_EQ(snapshot.groups.size(), 2);
        EXPECT_EQ(snapshot.groups[0].name, "Large");
        EXPECT_DOUBLE_EQ(snapshot.groups[0].gpuMs, 6.0);
        EXPECT_DOUBLE_EQ(snapshot.groups[0].percentOfTotal, 60.0);
        EXPECT_EQ(snapshot.groups[1].name, "Small");
        EXPECT_DOUBLE_EQ(snapshot.groups[1].gpuMs, 4.0);
        EXPECT_DOUBLE_EQ(snapshot.groups[1].percentOfTotal, 40.0);
    }

    TEST(GpuProfilerOverlayDataTests, GroupFallsBackToEnabledDescendantLeafSum)
    {
        GpuProfilerOverlayData data;
        const AZStd::vector<GpuProfilerPassData> passes{
            MakePass("Root", "Root", "", 0, false, true, 4.0),
            MakePass("Root/Group", "Group", "Root", 1, false, true, 0.0),
            MakePass("Root/Group/First", "First", "Group", 2, true, true, 1.5),
            MakePass("Root/Group/Second", "Second", "Group", 2, true, true, 2.5)
        };

        const GpuProfilerOverlaySnapshot snapshot = data.Update(passes, 4.0);

        ASSERT_EQ(snapshot.groups.size(), 1);
        EXPECT_EQ(snapshot.groups[0].name, "Group");
        EXPECT_DOUBLE_EQ(snapshot.groups[0].gpuMs, 4.0);
    }

    TEST(GpuProfilerOverlayDataTests, DisabledPassesAreExcluded)
    {
        GpuProfilerOverlayData data;
        const AZStd::vector<GpuProfilerPassData> passes{
            MakePass("Root", "Root", "", 0, false, true, 10.0),
            MakePass("Root/Enabled", "Enabled", "Root", 1, false, true, 2.0),
            MakePass("Root/Disabled", "Disabled", "Root", 1, false, false, 8.0),
            MakePass("Root/Disabled/Leaf", "Leaf", "Disabled", 2, true, false, 8.0)
        };

        const GpuProfilerOverlaySnapshot snapshot = data.Update(passes, 10.0);

        ASSERT_EQ(snapshot.groups.size(), 1);
        EXPECT_EQ(snapshot.groups[0].name, "Enabled");
        EXPECT_TRUE(snapshot.slowestPasses.empty());
    }

    TEST(GpuProfilerOverlayDataTests, SlowestLeavesAreOrderedAndLimited)
    {
        GpuProfilerOverlayData data;
        AZStd::vector<GpuProfilerPassData> passes{ MakePass("Root", "Root", "", 0, false, true, 20.0) };
        for (int index = 0; index < 12; ++index)
        {
            const AZStd::string name = AZStd::string::format("Pass%d", index);
            passes.push_back(MakePass(
                AZStd::string::format("Root/Group/%s", name.c_str()), name, "Group", 2, true, true, index + 1.0));
        }

        const GpuProfilerOverlaySnapshot snapshot = data.Update(passes, 20.0, 10);

        ASSERT_EQ(snapshot.slowestPasses.size(), 10);
        EXPECT_EQ(snapshot.slowestPasses[0].name, "Pass11");
        EXPECT_EQ(snapshot.slowestPasses[1].name, "Pass10");
        EXPECT_EQ(snapshot.slowestPasses[9].name, "Pass2");
    }

    TEST(GpuProfilerOverlayDataTests, EmaConvergesTowardNewPassTime)
    {
        GpuProfilerOverlayData data;
        const AZStd::vector<GpuProfilerPassData> firstFrame{
            MakePass("Root", "Root", "", 0, false, true, 10.0),
            MakePass("Root/Group", "Group", "Root", 1, false, true, 10.0)
        };
        const AZStd::vector<GpuProfilerPassData> secondFrame{
            MakePass("Root", "Root", "", 0, false, true, 20.0),
            MakePass("Root/Group", "Group", "Root", 1, false, true, 20.0)
        };

        EXPECT_DOUBLE_EQ(data.Update(firstFrame, 10.0).groups[0].gpuMs, 10.0);
        EXPECT_DOUBLE_EQ(data.Update(secondFrame, 20.0).groups[0].gpuMs, 11.0);
        EXPECT_DOUBLE_EQ(data.Update(secondFrame, 20.0).groups[0].gpuMs, 11.9);
    }

    TEST(GpuProfilerOverlayDataTests, ZeroTimestampsMarkTimingUnavailable)
    {
        GpuProfilerOverlayData data;
        const AZStd::vector<GpuProfilerPassData> passes{
            MakePass("Root", "Root", "", 0, false, true, 0.0),
            MakePass("Root/Group", "Group", "Root", 1, false, true, 0.0)
        };

        const GpuProfilerOverlaySnapshot snapshot = data.Update(passes, 0.0);

        EXPECT_FALSE(snapshot.timingAvailable);
        EXPECT_TRUE(snapshot.groups.empty());
        EXPECT_TRUE(snapshot.slowestPasses.empty());
    }

    TEST(GpuProfilerOverlayDataTests, CsvEscapesCommaInPassName)
    {
        const GpuProfilerPassData pass = MakePass("Root/Pass", "Opaque,Transparent", "Root", 1, true, true, 1.25);

        EXPECT_EQ(
            GpuProfilerOverlayData::FormatCsvPassRow(1, pass),
            "1,Root/Pass,\"Opaque,Transparent\",1,1,1.250000\n");
        EXPECT_EQ(GpuProfilerOverlayData::FormatCsvHeader(), "frame,pass_path,pass_name,depth,is_leaf,gpu_ms\n");
        EXPECT_EQ(GpuProfilerOverlayData::FormatCsvTotalRow(1, 1.25), "1,__total__,__total__,0,0,1.250000\n");
    }
}
