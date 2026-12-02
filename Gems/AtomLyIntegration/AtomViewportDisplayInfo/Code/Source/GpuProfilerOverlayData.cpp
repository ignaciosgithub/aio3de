/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include "GpuProfilerOverlayData.h"

#include <AzCore/std/math.h>
#include <AzCore/std/sort.h>

namespace AZ::Render
{
    namespace
    {
        bool IsPathDescendant(AZStd::string_view candidatePath, AZStd::string_view parentPath)
        {
            if (candidatePath.size() <= parentPath.size() ||
                candidatePath.substr(0, parentPath.size()) != parentPath)
            {
                return false;
            }

            const char separator = candidatePath[parentPath.size()];
            return separator == '/' || separator == '\\' || separator == '.';
        }

        bool IsDescendant(const GpuProfilerPassData& candidate, const GpuProfilerPassData& parent)
        {
            if (candidate.depth <= parent.depth)
            {
                return false;
            }

            return IsPathDescendant(candidate.path, parent.path) ||
                (candidate.depth == parent.depth + 1 && candidate.parentName == parent.name);
        }
    }

    GpuProfilerOverlaySnapshot GpuProfilerOverlayData::Update(
        const AZStd::vector<GpuProfilerPassData>& passes, double totalGpuMs, size_t slowestPassCount)
    {
        GpuProfilerOverlaySnapshot snapshot;
        snapshot.totalGpuMs = AZStd::max(0.0, totalGpuMs);

        for (const GpuProfilerPassData& pass : passes)
        {
            snapshot.timingAvailable |= pass.gpuMs > 0.0;
            if (pass.enabled)
            {
                UpdateEma(pass.path, pass.gpuMs);
            }
        }

        if (!snapshot.timingAvailable)
        {
            return snapshot;
        }

        for (const GpuProfilerPassData& pass : passes)
        {
            if (!pass.enabled || pass.depth != 1)
            {
                continue;
            }

            double groupMs = 0.0;
            if (pass.gpuMs > 0.0)
            {
                groupMs = GetEma(pass.path);
            }
            else
            {
                for (const GpuProfilerPassData& candidate : passes)
                {
                    if (candidate.enabled && candidate.isLeaf && IsDescendant(candidate, pass))
                    {
                        groupMs += GetEma(candidate.path);
                    }
                }
            }

            if (groupMs >= MinimumDisplayedPassMs)
            {
                snapshot.groups.push_back(
                    { pass.path, pass.name, groupMs,
                      snapshot.totalGpuMs > 0.0 ? groupMs / snapshot.totalGpuMs * 100.0 : 0.0 });
            }
        }

        AZStd::sort(
            snapshot.groups.begin(), snapshot.groups.end(),
            [](const GpuProfilerPassGroup& lhs, const GpuProfilerPassGroup& rhs)
            {
                if (lhs.gpuMs == rhs.gpuMs)
                {
                    return lhs.path < rhs.path;
                }
                return lhs.gpuMs > rhs.gpuMs;
            });

        for (const GpuProfilerPassData& pass : passes)
        {
            if (!pass.enabled || !pass.isLeaf)
            {
                continue;
            }

            const double gpuMs = GetEma(pass.path);
            if (gpuMs >= MinimumDisplayedPassMs)
            {
                snapshot.slowestPasses.push_back({ pass.path, pass.name, pass.parentName, gpuMs });
            }
        }

        AZStd::sort(
            snapshot.slowestPasses.begin(), snapshot.slowestPasses.end(),
            [](const GpuProfilerLeafPass& lhs, const GpuProfilerLeafPass& rhs)
            {
                if (lhs.gpuMs == rhs.gpuMs)
                {
                    return lhs.path < rhs.path;
                }
                return lhs.gpuMs > rhs.gpuMs;
            });
        if (snapshot.slowestPasses.size() > slowestPassCount)
        {
            snapshot.slowestPasses.resize(slowestPassCount);
        }

        return snapshot;
    }

    void GpuProfilerOverlayData::Reset()
    {
        m_emaByPath.clear();
    }

    AZStd::string GpuProfilerOverlayData::FormatCsvHeader()
    {
        return "frame,pass_path,pass_name,depth,is_leaf,gpu_ms\n";
    }

    AZStd::string GpuProfilerOverlayData::FormatCsvPassRow(AZ::u64 frame, const GpuProfilerPassData& pass)
    {
        return AZStd::string::format(
            "%llu,%s,%s,%d,%d,%.6f\n", static_cast<unsigned long long>(frame), EscapeCsvField(pass.path).c_str(),
            EscapeCsvField(pass.name).c_str(), pass.depth, pass.isLeaf ? 1 : 0, pass.gpuMs);
    }

    AZStd::string GpuProfilerOverlayData::FormatCsvTotalRow(AZ::u64 frame, double totalGpuMs)
    {
        return AZStd::string::format(
            "%llu,__total__,__total__,0,0,%.6f\n", static_cast<unsigned long long>(frame), totalGpuMs);
    }

    AZStd::string GpuProfilerOverlayData::EscapeCsvField(AZStd::string_view value)
    {
        const bool requiresEscaping = value.find_first_of(",\"\r\n") != AZStd::string_view::npos;
        if (!requiresEscaping)
        {
            return AZStd::string(value);
        }

        AZStd::string escaped;
        escaped.reserve(value.size() + 2);
        escaped.push_back('"');
        for (char character : value)
        {
            if (character == '"')
            {
                escaped.push_back('"');
            }
            escaped.push_back(character);
        }
        escaped.push_back('"');
        return escaped;
    }

    double GpuProfilerOverlayData::UpdateEma(AZStd::string_view path, double gpuMs)
    {
        auto entry = m_emaByPath.find(AZStd::string(path));
        if (entry == m_emaByPath.end())
        {
            return m_emaByPath.emplace(AZStd::string(path), AZStd::max(0.0, gpuMs)).first->second;
        }

        entry->second = EmaAlpha * AZStd::max(0.0, gpuMs) + (1.0 - EmaAlpha) * entry->second;
        return entry->second;
    }

    double GpuProfilerOverlayData::GetEma(AZStd::string_view path) const
    {
        const auto entry = m_emaByPath.find(AZStd::string(path));
        return entry != m_emaByPath.end() ? entry->second : 0.0;
    }
}
