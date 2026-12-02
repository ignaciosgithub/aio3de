/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */
#pragma once

#include <AzCore/base.h>
#include <AzCore/std/containers/unordered_map.h>
#include <AzCore/std/containers/vector.h>
#include <AzCore/std/string/string.h>
#include <AzCore/std/string/string_view.h>

namespace AZ::Render
{
    struct GpuProfilerPassData
    {
        AZStd::string path;
        AZStd::string name;
        AZStd::string parentName;
        int depth = 0;
        bool isLeaf = false;
        bool enabled = false;
        double gpuMs = 0.0;
    };

    struct GpuProfilerPassGroup
    {
        AZStd::string path;
        AZStd::string name;
        double gpuMs = 0.0;
        double percentOfTotal = 0.0;
    };

    struct GpuProfilerLeafPass
    {
        AZStd::string path;
        AZStd::string name;
        AZStd::string parentName;
        double gpuMs = 0.0;
    };

    struct GpuProfilerOverlaySnapshot
    {
        bool timingAvailable = false;
        double totalGpuMs = 0.0;
        AZStd::vector<GpuProfilerPassGroup> groups;
        AZStd::vector<GpuProfilerLeafPass> slowestPasses;
    };

    class GpuProfilerOverlayData
    {
    public:
        static constexpr double EmaAlpha = 0.1;
        static constexpr double MinimumDisplayedPassMs = 0.01;
        static constexpr size_t DefaultSlowestPassCount = 10;

        GpuProfilerOverlaySnapshot Update(
            const AZStd::vector<GpuProfilerPassData>& passes, double totalGpuMs,
            size_t slowestPassCount = DefaultSlowestPassCount);
        void Reset();

        static AZStd::string FormatCsvHeader();
        static AZStd::string FormatCsvPassRow(AZ::u64 frame, const GpuProfilerPassData& pass);
        static AZStd::string FormatCsvTotalRow(AZ::u64 frame, double totalGpuMs);

    private:
        static AZStd::string EscapeCsvField(AZStd::string_view value);
        double UpdateEma(AZStd::string_view path, double gpuMs);
        double GetEma(AZStd::string_view path) const;

        AZStd::unordered_map<AZStd::string, double> m_emaByPath;
    };
}
