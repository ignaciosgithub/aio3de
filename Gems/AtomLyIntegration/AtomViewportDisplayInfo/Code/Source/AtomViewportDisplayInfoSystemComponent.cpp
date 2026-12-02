/*
 * Copyright (c) Contributors to the Open 3D Engine Project.
 * For complete copyright and license terms please see the LICENSE at the root of this distribution.
 *
 * SPDX-License-Identifier: Apache-2.0 OR MIT
 *
 */

#include "AtomViewportDisplayInfoSystemComponent.h"
#include "GpuProfilerOverlayData.h"

#include <AzCore/Serialization/SerializeContext.h>
#include <AzCore/Serialization/EditContext.h>
#include <AzCore/Serialization/EditContextConstants.inl>

#include <AzCore/Console/IConsole.h>
#include <AzCore/Debug/Trace.h>
#include <AzCore/IO/FileIO.h>
#include <AzCore/Interface/Interface.h>
#include <AzCore/PlatformIncl.h>
#include <AzCore/std/algorithm.h>
#include <AzCore/std/sort.h>
#include <Atom/RPI.Public/Image/ImageSystemInterface.h>
#include <Atom/RPI.Public/Image/StreamingImagePool.h>
#include <Atom/RPI.Public/GpuQuery/GpuPassProfiler.h>
#include <Atom/RPI.Public/Pass/ParentPass.h>
#include <Atom/RPI.Public/RenderPipeline.h>
#include <Atom/RPI.Public/ViewportContextBus.h>
#include <Atom/RPI.Public/ViewportContext.h>
#include <Atom/RPI.Public/View.h>
#include <Atom/RHI/Factory.h>
#include <Atom/RHI/RHISystemInterface.h>
#include <Atom/RHI/RHIMemoryStatisticsInterface.h>
#include <Atom/RHI.Reflect/MemoryUsage.h>

#include <CryCommon/ISystem.h>
#include <CryCommon/IConsole.h>

#include <ctime>

namespace AZ::Render
{
    AZ_CVAR(int, r_displayInfo, 1, [](const int& newDisplayInfoVal)->void
        {
            // Forward this event to the system component so it can update accordingly.
            // This callback only gets triggered by console commands, so this will not recurse.
            AtomBridge::AtomViewportInfoDisplayRequestBus::Broadcast(
                &AtomBridge::AtomViewportInfoDisplayRequestBus::Events::SetDisplayState,
                aznumeric_cast<AtomBridge::ViewportInfoDisplayState>(newDisplayInfoVal)
            );
        }, AZ::ConsoleFunctorFlags::DontReplicate,
        "Toggles debugging information display.\n"
        "Usage: r_displayInfo [0=off/1=show/2=enhanced/3=compact]"
    );
    AZ_CVAR(float, r_fpsCalcInterval, 1.0f, nullptr, AZ::ConsoleFunctorFlags::DontReplicate,
        "The time period over which to calculate the framerate for r_displayInfo."
    );

    AZ_CVAR(int, r_gpuProfilerOverlay, 0, nullptr, AZ::ConsoleFunctorFlags::DontReplicate,
        "GPU profiler overlay level: 0=off, 1=summary and groups, 2=also show the ten slowest leaf passes."
    );
    AZ_CVAR(AZ::u32, r_gpuProfilerCaptureFrames, 0, nullptr, AZ::ConsoleFunctorFlags::DontReplicate,
        "Capture this many GPU-timed frames to @user@/Profiling as a CSV file."
    );

    AZ_CVAR(
        AZ::Vector2, r_topRightBorderPadding, AZ::Vector2(-40.0f, 22.0f), nullptr, AZ::ConsoleFunctorFlags::DontReplicate,
        "The top right border padding for the viewport debug display text");

    void AtomViewportDisplayInfoSystemComponent::Reflect(AZ::ReflectContext* context)
    {
        if (AZ::SerializeContext* serialize = azrtti_cast<AZ::SerializeContext*>(context))
        {
            serialize->Class<AtomViewportDisplayInfoSystemComponent, AZ::Component>()
                ->Version(0)
                ;

            if (AZ::EditContext* ec = serialize->GetEditContext())
            {
                ec->Class<AtomViewportDisplayInfoSystemComponent>("Viewport Display Info", "Manages debug viewport information through r_displayInfo")
                    ->ClassElement(Edit::ClassElements::EditorData, "")
                        ->Attribute(Edit::Attributes::AutoExpand, true)
                    ;
            }
        }
    }

    void AtomViewportDisplayInfoSystemComponent::GetProvidedServices(AZ::ComponentDescriptor::DependencyArrayType& provided)
    {
        provided.push_back(AZ_CRC_CE("ViewportDisplayInfoService"));
    }

    void AtomViewportDisplayInfoSystemComponent::GetIncompatibleServices(AZ::ComponentDescriptor::DependencyArrayType& incompatible)
    {
        incompatible.push_back(AZ_CRC_CE("ViewportDisplayInfoService"));
    }

    void AtomViewportDisplayInfoSystemComponent::GetRequiredServices(AZ::ComponentDescriptor::DependencyArrayType& required)
    {
        required.push_back(AZ_CRC_CE("RPISystem"));
    }

    void AtomViewportDisplayInfoSystemComponent::GetDependentServices([[maybe_unused]] AZ::ComponentDescriptor::DependencyArrayType& dependent)
    {
    }

    void AtomViewportDisplayInfoSystemComponent::Activate()
    {
        AZ::Name apiName = AZ::RHI::Factory::Get().GetName();
        if (!apiName.IsEmpty())
        {
            m_rendererDescription = AZStd::string::format("Atom using %s RHI", apiName.GetCStr());
        }

        AZ::RPI::ViewportContextNotificationBus::Handler::BusConnect(
            AZ::RPI::ViewportContextRequests::Get()->GetDefaultViewportContextName());
        AZ::AtomBridge::AtomViewportInfoDisplayRequestBus::Handler::BusConnect();
    }

    void AtomViewportDisplayInfoSystemComponent::Deactivate()
    {
        UpdateGpuProfilerTimestampQueries({}, false);
        if (m_captureFramesRemaining > 0)
        {
            m_captureFile.Close();
            m_captureFramesRemaining = 0;
            r_gpuProfilerCaptureFrames = 0;
        }
        AZ::AtomBridge::AtomViewportInfoDisplayRequestBus::Handler::BusDisconnect();
        AZ::RPI::ViewportContextNotificationBus::Handler::BusDisconnect();
    }

    AZ::RPI::ViewportContextPtr AtomViewportDisplayInfoSystemComponent::GetViewportContext() const
    {
        return AZ::RPI::ViewportContextRequests::Get()->GetDefaultViewportContext();
    }

    void AtomViewportDisplayInfoSystemComponent::DrawLine(AZStd::string_view line, AZ::Color color)
    {
        m_drawParams.m_color = color;
        AZ::Vector2 textSize = m_fontDrawInterface->GetTextSize(m_drawParams, line);
        m_fontDrawInterface->DrawScreenAlignedText2d(m_drawParams, line);
        m_drawParams.m_position.SetY(m_drawParams.m_position.GetY() + textSize.GetY() + m_lineSpacing);
    }

    void AtomViewportDisplayInfoSystemComponent::OnRenderTick()
    {
        auto fontQueryInterface = AZ::Interface<AzFramework::FontQueryInterface>::Get();
        if (!m_fontDrawInterface && fontQueryInterface)
        {
            m_fontDrawInterface =
                fontQueryInterface->GetDefaultFontDrawInterface();
        }
        AZ::RPI::ViewportContextPtr viewportContext = GetViewportContext();

        if (!viewportContext || !viewportContext->GetRenderScene())
        {
            return;
        }

        m_fpsInterval = AZStd::chrono::seconds(static_cast<AZStd::sys_time_t>(r_fpsCalcInterval));

        UpdateFramerate();
        UpdateGpuProfiler(viewportContext);

        if (!m_fontDrawInterface || !fontQueryInterface)
        {
            return;
        }

        const AtomBridge::ViewportInfoDisplayState displayLevel = GetDisplayState();

        if (displayLevel != AtomBridge::ViewportInfoDisplayState::NoInfo && m_updateRootPassQuery)
        {
            if (auto currentPipeline = viewportContext->GetCurrentPipeline())
            {
                if (auto rootPass = currentPipeline->GetRootPass())
                {
                    rootPass->SetPipelineStatisticsQueryEnabled(displayLevel != AtomBridge::ViewportInfoDisplayState::CompactInfo);
                    m_updateRootPassQuery = false;
                }
            }
        }

        auto viewportSize = viewportContext->GetViewportSize();
        m_drawParams.m_drawViewportId = viewportContext->GetId();
        m_drawParams.m_color = AZ::Colors::White;
        m_drawParams.m_scale = AZ::Vector2(BaseFontSize);
        m_drawParams.m_hAlign = AzFramework::TextHorizontalAlignment::Right;
        m_drawParams.m_monospace = false;
        m_drawParams.m_depthTest = false;
        m_drawParams.m_virtual800x600ScreenSize = false;
        m_drawParams.m_scaleWithWindow = false;
        m_drawParams.m_multiline = true;
        m_drawParams.m_lineSpacing = 0.5f;

        const float lineHeight = m_fontDrawInterface->GetTextSize(m_drawParams, " ").GetY();
        m_lineSpacing = lineHeight * m_drawParams.m_lineSpacing;

        if (r_gpuProfilerOverlay > 0)
        {
            DrawGpuProfilerOverlay(viewportContext);
        }

        if (displayLevel == AtomBridge::ViewportInfoDisplayState::NoInfo)
        {
            return;
        }

        m_drawParams.m_position = AZ::Vector3(static_cast<float>(viewportSize.m_width), 0.0f, 1.0f) +
            AZ::Vector3(r_topRightBorderPadding) * viewportContext->GetDpiScalingFactor();

        DrawRendererInfo();
        if (displayLevel == AtomBridge::ViewportInfoDisplayState::FullInfo)
        {
            DrawCameraInfo();
        }
        if (displayLevel != AtomBridge::ViewportInfoDisplayState::CompactInfo)
        {
            DrawPassInfo();
        }
        DrawMemoryInfo();
        DrawFramerate();
    }

    void AtomViewportDisplayInfoSystemComponent::UpdateGpuProfiler(
        const AZ::RPI::ViewportContextPtr& viewportContext)
    {
        if (r_gpuProfilerCaptureFrames > AZ::u32{ 0 } && m_captureFramesRemaining == 0)
        {
            StartGpuProfilerCapture(r_gpuProfilerCaptureFrames);
        }

        const bool overlayEnabled = r_gpuProfilerOverlay > 0;
        const bool captureRunning = m_captureFramesRemaining > 0;
        if (!overlayEnabled && !captureRunning)
        {
            if (m_timestampQueryRootPass)
            {
                UpdateGpuProfilerTimestampQueries({}, false);
            }
            return;
        }

        AZ::RPI::RenderPipelinePtr currentPipeline = viewportContext->GetCurrentPipeline();
        AZ::RHI::Ptr<AZ::RPI::ParentPass> rootPass =
            currentPipeline ? currentPipeline->GetRootPass() : AZ::RHI::Ptr<AZ::RPI::ParentPass>{};
        UpdateGpuProfilerTimestampQueries(rootPass, true);
        if (m_gpuProfilerWarmupTicks > 0)
        {
            --m_gpuProfilerWarmupTicks;
            return;
        }

        AZStd::vector<GpuProfilerPassData> passes;
        double totalGpuMs = 0.0;
        if (rootPass)
        {
            auto database = m_gpuPassProfiler.CreatePassEntriesDatabase(rootPass);
            AZ::RPI::TimestampResult totalGpuTimestamp;
            bool hasTotalGpuTimestamp = false;
            passes.reserve(database.size());

            for (const auto& [path, entry] : database)
            {
                AZ_UNUSED(path);
                if (entry.m_enabled && entry.m_timestampResult.GetDurationInTicks() > 0)
                {
                    if (hasTotalGpuTimestamp)
                    {
                        totalGpuTimestamp.Add(entry.m_timestampResult);
                    }
                    else
                    {
                        totalGpuTimestamp = entry.m_timestampResult;
                        hasTotalGpuTimestamp = true;
                    }
                }

                int depth = 0;
                AZStd::string parentName;
                for (const auto* parent = entry.m_parent; parent; parent = parent->m_parent)
                {
                    ++depth;
                    if (depth == 1)
                    {
                        parentName = parent->m_name.GetCStr();
                    }
                }

                passes.push_back(
                    { entry.m_path.GetCStr(), entry.m_name.GetCStr(), AZStd::move(parentName), depth, !entry.m_isParent,
                      entry.m_enabled,
                      static_cast<double>(entry.m_timestampResult.GetDurationInNanoseconds()) / 1000000.0 });
            }

            if (hasTotalGpuTimestamp)
            {
                totalGpuMs = static_cast<double>(totalGpuTimestamp.GetDurationInNanoseconds()) / 1000000.0;
            }
        }

        const GpuProfilerOverlaySnapshot currentSnapshot = m_gpuProfilerOverlayData.Update(passes, totalGpuMs);
        const auto now = AZStd::chrono::steady_clock::now();
        if (overlayEnabled &&
            (!m_lastGpuProfilerSnapshotUpdate ||
                now - m_lastGpuProfilerSnapshotUpdate.value() >= AZStd::chrono::milliseconds(250)))
        {
            m_displayedGpuProfilerSnapshot = currentSnapshot;
            m_lastGpuProfilerSnapshotUpdate = now;
        }

        if (captureRunning)
        {
            CaptureGpuProfilerFrame(passes, totalGpuMs);
        }
    }

    void AtomViewportDisplayInfoSystemComponent::UpdateGpuProfilerTimestampQueries(
        const AZ::RHI::Ptr<AZ::RPI::ParentPass>& rootPass, bool profilingEnabled)
    {
        if (m_timestampQueryRootPass.get() != rootPass.get())
        {
            if (m_timestampQueryRootPass && m_enabledTimestampQueriesByComponent)
            {
                m_timestampQueryRootPass->SetTimestampQueryEnabled(false);
            }
            m_timestampQueryRootPass = {};
            m_enabledTimestampQueriesByComponent = false;
            m_gpuProfilerWarmupTicks = 0;
        }

        if (profilingEnabled && rootPass)
        {
            if (!rootPass->IsTimestampQueryEnabled())
            {
                rootPass->SetTimestampQueryEnabled(true);
                // Only warm up on the first enable; re-enabling after another tool turned queries off must not
                // restart the warmup, or a tool that toggles queries every few ticks would stall sampling.
                if (!m_enabledTimestampQueriesByComponent)
                {
                    m_gpuProfilerWarmupTicks = GpuProfilerWarmupTicks;
                    m_gpuProfilerOverlayData.Reset();
                    m_displayedGpuProfilerSnapshot = {};
                    m_lastGpuProfilerSnapshotUpdate.reset();
                }
                m_timestampQueryRootPass = rootPass;
                m_enabledTimestampQueriesByComponent = true;
            }
        }
        else if (m_timestampQueryRootPass && m_enabledTimestampQueriesByComponent)
        {
            if (m_timestampQueryRootPass->IsTimestampQueryEnabled())
            {
                m_timestampQueryRootPass->SetTimestampQueryEnabled(false);
            }
            m_timestampQueryRootPass = {};
            m_enabledTimestampQueriesByComponent = false;
            m_gpuProfilerWarmupTicks = 0;
        }
    }

    void AtomViewportDisplayInfoSystemComponent::StartGpuProfilerCapture(AZ::u32 frameCount)
    {
        AZ::IO::FileIOBase* fileIO = AZ::IO::FileIOBase::GetInstance();
        const char* userPath = fileIO ? fileIO->GetAlias("@user@") : nullptr;
        if (!userPath)
        {
            AZ_Warning("GpuProfilerOverlay", false, "Unable to resolve @user@; GPU pass capture was not started.");
            r_gpuProfilerCaptureFrames = 0;
            return;
        }

        const AZStd::string directory = AZStd::string::format("%s/Profiling", userPath);
        if (!fileIO->CreatePath(directory.c_str()))
        {
            AZ_Warning(
                "GpuProfilerOverlay", false, "Unable to create GPU pass capture directory %s.", directory.c_str());
            r_gpuProfilerCaptureFrames = 0;
            return;
        }

        const time_t captureTime = time(nullptr);
        tm localTime{};
#if defined(AZ_COMPILER_MSVC)
        localtime_s(&localTime, &captureTime);
#else
        localtime_r(&captureTime, &localTime);
#endif
        char timestamp[32]{};
        strftime(timestamp, sizeof(timestamp), "%Y%m%d_%H%M%S", &localTime);
        m_capturePath = AZStd::string::format("%s/GpuPasses_%s.csv", directory.c_str(), timestamp);
        if (AZ::IO::SystemFile::Exists(m_capturePath.c_str()))
        {
            bool foundAvailablePath = false;
            for (int suffix = 2; suffix <= 99; ++suffix)
            {
                AZStd::string candidatePath =
                    AZStd::string::format("%s/GpuPasses_%s_%d.csv", directory.c_str(), timestamp, suffix);
                if (!AZ::IO::SystemFile::Exists(candidatePath.c_str()))
                {
                    m_capturePath = AZStd::move(candidatePath);
                    foundAvailablePath = true;
                    break;
                }
            }
            if (!foundAvailablePath)
            {
                AZ_Warning(
                    "GpuProfilerOverlay", false,
                    "Unable to find a unique GPU pass capture path for timestamp %s; capture was not started.",
                    timestamp);
                r_gpuProfilerCaptureFrames = 0;
                m_capturePath.clear();
                return;
            }
        }
        if (!m_captureFile.Open(
                m_capturePath.c_str(), AZ::IO::SystemFile::SF_OPEN_CREATE | AZ::IO::SystemFile::SF_OPEN_WRITE_ONLY))
        {
            AZ_Warning("GpuProfilerOverlay", false, "Unable to open GPU pass capture file %s.", m_capturePath.c_str());
            r_gpuProfilerCaptureFrames = 0;
            m_capturePath.clear();
            return;
        }

        const AZStd::string header = GpuProfilerOverlayData::FormatCsvHeader();
        if (!WriteCaptureText(header))
        {
            return;
        }
        m_captureFramesRemaining = frameCount;
        m_captureTicksWithoutTimestamps = 0;
        m_captureFrameIndex = 0;
        m_captureGroupAverages.clear();
    }

    bool AtomViewportDisplayInfoSystemComponent::WriteCaptureText(const AZStd::string& text)
    {
        if (m_captureFile.Write(text.data(), text.size()) == text.size())
        {
            return true;
        }

        FinishGpuProfilerCapture(GpuProfilerCaptureFinishReason::WriteFailed);
        return false;
    }

    void AtomViewportDisplayInfoSystemComponent::CaptureGpuProfilerFrame(
        const AZStd::vector<GpuProfilerPassData>& passes, double totalGpuMs)
    {
        const bool hasTimestamps = AZStd::any_of(
            passes.begin(), passes.end(), [](const GpuProfilerPassData& pass) { return pass.gpuMs > 0.0; });
        if (!hasTimestamps)
        {
            if (m_captureFrameIndex == 0 && ++m_captureTicksWithoutTimestamps >= 600)
            {
                FinishGpuProfilerCapture(GpuProfilerCaptureFinishReason::TimingUnavailable);
            }
            return;
        }

        ++m_captureFrameIndex;
        for (const GpuProfilerPassData& pass : passes)
        {
            if (pass.enabled && pass.gpuMs > 0.0)
            {
                const AZStd::string row = GpuProfilerOverlayData::FormatCsvPassRow(m_captureFrameIndex, pass);
                if (!WriteCaptureText(row))
                {
                    return;
                }
            }
        }
        const AZStd::string totalRow = GpuProfilerOverlayData::FormatCsvTotalRow(m_captureFrameIndex, totalGpuMs);
        if (!WriteCaptureText(totalRow))
        {
            return;
        }

        GpuProfilerOverlayData rawFrameData;
        const GpuProfilerOverlaySnapshot rawSnapshot = rawFrameData.Update(passes, totalGpuMs);
        for (const GpuProfilerPassGroup& group : rawSnapshot.groups)
        {
            CaptureGroupAverage& average = m_captureGroupAverages[group.path];
            average.name = group.name;
            average.totalGpuMs += group.gpuMs;
            ++average.frameCount;
        }

        --m_captureFramesRemaining;
        if (m_captureFramesRemaining == 0)
        {
            FinishGpuProfilerCapture(GpuProfilerCaptureFinishReason::Completed);
        }
    }

    void AtomViewportDisplayInfoSystemComponent::FinishGpuProfilerCapture(GpuProfilerCaptureFinishReason reason)
    {
        m_captureFile.Close();

        if (reason == GpuProfilerCaptureFinishReason::TimingUnavailable)
        {
            AZ_Warning(
                "GpuProfilerOverlay", false,
                "GPU timing is unavailable; capture aborted after 600 ticks with no nonzero timestamps. Partial CSV: %s",
                m_capturePath.c_str());
        }
        else if (reason == GpuProfilerCaptureFinishReason::WriteFailed)
        {
            AZ_Warning(
                "GpuProfilerOverlay", false,
                "Failed to write GPU pass capture %s (disk full?); capture aborted.", m_capturePath.c_str());
        }
        else
        {
            AZStd::vector<AZStd::pair<AZStd::string, double>> averages;
            averages.reserve(m_captureGroupAverages.size());
            for (const auto& [path, group] : m_captureGroupAverages)
            {
                AZ_UNUSED(path);
                if (group.frameCount > 0)
                {
                    averages.emplace_back(group.name, group.totalGpuMs / group.frameCount);
                }
            }
            AZStd::sort(
                averages.begin(), averages.end(),
                [](const auto& lhs, const auto& rhs) { return lhs.second > rhs.second; });

            AZStd::string summary;
            for (const auto& [name, averageGpuMs] : averages)
            {
                summary += AZStd::string::format("  %s  %.2f ms\n", name.c_str(), averageGpuMs);
            }
            AZ_TracePrintf(
                "GpuProfilerOverlay", "GPU pass capture saved to %s\nPer-direct-child average GPU time:\n%s",
                m_capturePath.c_str(), summary.c_str());
        }

        r_gpuProfilerCaptureFrames = 0;
        m_captureFramesRemaining = 0;
        m_captureTicksWithoutTimestamps = 0;
        m_captureFrameIndex = 0;
        m_captureGroupAverages.clear();
    }

    void AtomViewportDisplayInfoSystemComponent::DrawGpuProfilerOverlay(
        const AZ::RPI::ViewportContextPtr& viewportContext)
    {
        AzFramework::TextDrawParameters overlayParams = m_drawParams;
        AZ::Vector3 padding(r_topRightBorderPadding);
        padding.SetX(AZStd::abs(padding.GetX()));
        overlayParams.m_position = padding * viewportContext->GetDpiScalingFactor();
        overlayParams.m_hAlign = AzFramework::TextHorizontalAlignment::Left;

        const float lineSpacing = m_fontDrawInterface->GetTextSize(overlayParams, " ").GetY() * overlayParams.m_lineSpacing;
        auto drawLine = [this, &overlayParams, lineSpacing](AZStd::string_view line)
        {
            m_fontDrawInterface->DrawScreenAlignedText2d(overlayParams, line);
            const float textHeight = m_fontDrawInterface->GetTextSize(overlayParams, line).GetY();
            overlayParams.m_position.SetY(overlayParams.m_position.GetY() + textHeight + lineSpacing);
        };

        double averageFps = 0.0;
        double averageFrameMs = 0.0;
        if (m_fpsHistory.size() > 1)
        {
            const AZStd::chrono::duration<double> deltaTime = m_fpsHistory.back() - m_fpsHistory.front();
            averageFps = AZStd::chrono::seconds(m_fpsHistory.size()) / deltaTime;
            averageFrameMs = 1000.0 / averageFps;
        }

        if (!m_displayedGpuProfilerSnapshot.timingAvailable)
        {
            drawLine("GPU timing unavailable (null RHI or timestamps unsupported)");
            drawLine(AZStd::string::format("CPU frame %.2f ms (%.0f FPS)", averageFrameMs, averageFps));
            return;
        }

        const double busyPercent = averageFrameMs > 0.0
            ? AZStd::min(100.0, m_displayedGpuProfilerSnapshot.totalGpuMs / averageFrameMs * 100.0)
            : 0.0;
        drawLine(AZStd::string::format(
            "GPU %.2f ms | CPU frame %.2f ms (%.0f FPS) | GPU busy %.0f%%",
            m_displayedGpuProfilerSnapshot.totalGpuMs, averageFrameMs, averageFps, busyPercent));

        for (const GpuProfilerPassGroup& group : m_displayedGpuProfilerSnapshot.groups)
        {
            drawLine(AZStd::string::format("  %s  %.2f ms  %.0f%%", group.name.c_str(), group.gpuMs, group.percentOfTotal));
        }

        if (r_gpuProfilerOverlay >= 2)
        {
            drawLine("Slowest passes");
            for (const GpuProfilerLeafPass& pass : m_displayedGpuProfilerSnapshot.slowestPasses)
            {
                drawLine(AZStd::string::format(
                    "  %s (%s)  %.2f ms", pass.name.c_str(), pass.parentName.c_str(), pass.gpuMs));
            }
        }
    }

    AtomBridge::ViewportInfoDisplayState AtomViewportDisplayInfoSystemComponent::GetDisplayState() const
    {
        return aznumeric_cast<AtomBridge::ViewportInfoDisplayState>(r_displayInfo.operator int());
    }

    void AtomViewportDisplayInfoSystemComponent::SetDisplayState(AtomBridge::ViewportInfoDisplayState state)
    {
        r_displayInfo = aznumeric_cast<int>(state);
        AtomBridge::AtomViewportInfoDisplayNotificationBus::Broadcast(
            &AtomBridge::AtomViewportInfoDisplayNotificationBus::Events::OnViewportInfoDisplayStateChanged,
            state);
        m_updateRootPassQuery = true;
    }

    void AtomViewportDisplayInfoSystemComponent::DrawRendererInfo()
    {
        DrawLine(m_rendererDescription, AZ::Colors::Yellow);

        // resolution and MSAA state
        AZ::RPI::ViewportContextPtr viewportContext = GetViewportContext();
        const RHI::MultisampleState& multisampleState = RPI::RPISystemInterface::Get()->GetApplicationMultisampleState();

        AZ::RPI::ScenePtr pScene = viewportContext->GetRenderScene();
       
        AZStd::string defaultAA = "MSAA";
        bool hasAAMethod = false;
        if (pScene != nullptr)
        {
            AZ::RPI::RenderPipelinePtr pPipeline = pScene->GetDefaultRenderPipeline();
 
            AZ::RPI::AntiAliasingMode defaultAAMethod = pPipeline->GetActiveAAMethod();
            defaultAA = AZ::RPI::RenderPipeline::GetAAMethodNameByIndex(defaultAAMethod);
            hasAAMethod = (defaultAAMethod != AZ::RPI::AntiAliasingMode::MSAA && defaultAAMethod != AZ::RPI::AntiAliasingMode::Default);
        }
        auto resolutionStr =
            AZStd::string::format(
                "Resolution: %dx%d", viewportContext->GetViewportSize().m_width, viewportContext->GetViewportSize().m_height);
        auto msaaStr =
            multisampleState.m_samples > 1 ? AZStd::string::format("MSAA %dx", multisampleState.m_samples) : AZStd::string("NoMSAA");
 
        if (hasAAMethod)
        {
            if (multisampleState.m_samples > 1)
            {
                DrawLine(AZStd::string::format("%s (%s + %s)", resolutionStr.c_str(), defaultAA.c_str(), msaaStr.c_str()));
            }
            else
            {
                DrawLine(AZStd::string::format("%s (%s)", resolutionStr.c_str(), defaultAA.c_str()));
            }
        }
        else
        {
            DrawLine(AZStd::string::format("%s (%s)", resolutionStr.c_str(), msaaStr.c_str()));
        }

        if(viewportContext->GetCurrentPipeline())   // avoid VR crash on nullptr
        {
            DrawLine(AZStd::string::format("Render pipeline: %s", viewportContext->GetCurrentPipeline()->GetId().GetCStr()));
        }
    }

    void AtomViewportDisplayInfoSystemComponent::DrawCameraInfo()
    {
        AZ::RPI::ViewportContextPtr viewportContext = GetViewportContext();
        AZ::RPI::ViewPtr currentView = viewportContext->GetDefaultView();
        if (currentView == nullptr)
        {
            return;
        }

        AzFramework::CameraState cameraState;
        AzFramework::SetCameraClippingVolumeFromPerspectiveFovMatrixRH(cameraState, currentView->GetViewToClipMatrix());
        const AZ::Transform transform = currentView->GetCameraTransform();
        const AZ::Vector3 translation = transform.GetTranslation();
        const AZ::Vector3 rotation = transform.GetEulerDegrees();
        DrawLine(AZStd::string::format(
            "CamPos=%.2f %.2f %.2f Angl=%3.0f %3.0f %4.0f ZN=%.2f ZF=%.0f",
            translation.GetX(), translation.GetY(), translation.GetZ(),
            rotation.GetX(), rotation.GetY(), rotation.GetZ(),
            cameraState.m_nearClip, cameraState.m_farClip
        ));
    }

    void AtomViewportDisplayInfoSystemComponent::DrawPassInfo()
    {
        AZ::RPI::ViewportContextPtr viewportContext = GetViewportContext();
        if (!viewportContext->GetCurrentPipeline())
        {
            return;
        }
        auto rootPass = viewportContext->GetCurrentPipeline()->GetRootPass();

        RPI::PassSystemFrameStatistics passSystemFrameStatistics = AZ::RPI::PassSystemInterface::Get()->GetFrameStatistics();

        DrawLine(AZStd::string::format(
            "RenderPasses: %d",
            passSystemFrameStatistics.m_numRenderPassesExecuted
        ));
        DrawLine(AZStd::string::format(
            "Total Draw Item Count: %d  Max Draw Items in a Pass: %d",
            passSystemFrameStatistics.m_totalDrawItemsRendered,
            passSystemFrameStatistics.m_maxDrawItemsRenderedInAPass
        ));
    }

    void AtomViewportDisplayInfoSystemComponent::UpdateFramerate()
    {
        auto currentTime = AZStd::chrono::steady_clock::now();
        while (!m_fpsHistory.empty() && (currentTime - m_fpsHistory.front()) > m_fpsInterval)
        {
            m_fpsHistory.pop_front();
        }
        m_fpsHistory.push_back(currentTime);
    }

    void AtomViewportDisplayInfoSystemComponent::DrawMemoryInfo()
    {
        RHI::RHISystemInterface* rhi = RHI::RHISystemInterface::Get();
        if (!rhi)
        {
            return;
        }

        RHI::RHIMemoryStatisticsInterface* rhiMemStats = RHI::RHIMemoryStatisticsInterface::Get();
        if (!rhiMemStats)
        {
            return;
        }

        const RHI::MemoryStatistics* stats = rhiMemStats->GetMemoryStatistics();
        if (!stats)
        {
            return;
        }

        // Accumulate total device memory pressure (reserved, resident)
        size_t deviceResident = 0;
        size_t deviceReserved = 0;

        for (const auto& heap : stats->m_heaps)
        {
            if (heap.m_heapMemoryType == RHI::HeapMemoryLevel::Device)
            {
                deviceResident += heap.m_memoryUsage.m_usedResidentInBytes;                
                deviceReserved += heap.m_memoryUsage.m_totalResidentInBytes;
            }
        }

        // Fallback if the information from the heaps is not available, we use the pools instead.
        if (deviceResident == 0 || deviceReserved == 0)
        {
            deviceResident = deviceReserved = 0;
            for (const auto& pool : stats->m_pools)
            {
                deviceReserved += pool.m_memoryUsage.GetHeapMemoryUsage(RHI::HeapMemoryLevel::Device).m_totalResidentInBytes;
                deviceResident += pool.m_memoryUsage.GetHeapMemoryUsage(RHI::HeapMemoryLevel::Device).m_usedResidentInBytes;
            }
        }

        // Query for available device memory
        float availableDeviceMemoryMB = 0.f;

        static constexpr size_t MB = 1u << 20;

        if (RHI::Device* device = rhi->GetDevice(); device)
        {
            const RHI::PhysicalDeviceDescriptor& deviceDesc = device->GetPhysicalDevice().GetDescriptor();
            availableDeviceMemoryMB =
                static_cast<float>(deviceDesc.m_heapSizePerLevel[static_cast<size_t>(RHI::HeapMemoryLevel::Device)]) / MB;
        }

        float deviceResidentMB = static_cast<float>(deviceResident) / MB;
        float deviceReservedMB = static_cast<float>(deviceReserved) / MB;

        AZ::Color deviceMemoryColor = AZ::Colors::White;
        if (availableDeviceMemoryMB != 0.f)
        {
            // Highlight text based on device memory pressure
            if (deviceResidentMB > 0.6f * availableDeviceMemoryMB)
            {
                deviceMemoryColor = AZ::Colors::Yellow;
            }
            else if (deviceResidentMB > 0.8f * availableDeviceMemoryMB)
            {
                deviceMemoryColor = AZ::Colors::Red;
            }
        }
        DrawLine(
            AZStd::string::format(
                "VRAM (resident/reserved): %.2f / %.2f MiB | %.2f available", deviceResidentMB, deviceReservedMB, availableDeviceMemoryMB),
            deviceMemoryColor);

        // RPI default StreamingImagePool usage
        Data::Instance<RPI::StreamingImagePool> streamingImagePool = RPI::ImageSystemInterface::Get()->GetSystemStreamingPool();
        const RHI::HeapMemoryUsage& imagePoolMemoryUsage = streamingImagePool->GetRHIPool()->GetHeapMemoryUsage(RHI::HeapMemoryLevel::Device);

        float imagePoolUsedAllocatedMB = static_cast<float>(imagePoolMemoryUsage.m_usedResidentInBytes) / MB;
        float imagePoolTotalAllocatedMB = static_cast<float>(imagePoolMemoryUsage.m_totalResidentInBytes) / MB;
        float imagePoolBudgetMB = static_cast<float>(imagePoolMemoryUsage.m_budgetInBytes) / MB;
        bool supportTiledImage = streamingImagePool->GetRHIPool()->SupportTiledImage();
        AZ::Color fontColor = AZ::Colors::White;
        if (streamingImagePool->IsMemoryLow())
        {
            fontColor = AZ::Colors::Red;
        }

        DrawLine(
            AZStd::string::format("Texture %s (used/allocated/budget): %.2f / %.2f/%.2f MiB", supportTiledImage?"Tiled":"", imagePoolUsedAllocatedMB, imagePoolTotalAllocatedMB, imagePoolBudgetMB),
            fontColor
        );
    }

    void AtomViewportDisplayInfoSystemComponent::DrawFramerate()
    {
        AZStd::optional<AZStd::chrono::steady_clock::time_point> lastTime;
        double minFPS = DBL_MAX;
        double maxFPS = 0;
        AZStd::chrono::duration<double> deltaTime;
        for (const auto& time : m_fpsHistory)
        {
            if (lastTime.has_value())
            {
                deltaTime = time - lastTime.value();
                double fps = AZStd::chrono::seconds(1) / deltaTime;
                minFPS = AZStd::min(minFPS, fps);
                maxFPS = AZStd::max(maxFPS, fps);
            }
            lastTime = time;
        }

        double averageFPS = 0;
        double averageFrameMs = 0;
        if (m_fpsHistory.size() > 1)
        {
            deltaTime = m_fpsHistory.back() - m_fpsHistory.front();
            averageFPS = AZStd::chrono::seconds(m_fpsHistory.size()) / deltaTime;
            averageFrameMs = 1000.0f/averageFPS;
        }

        const double frameIntervalSeconds = m_fpsInterval.count();

        auto ClampedFloatDisplay = [](double value, const char* format) -> AZStd::string
        {
            constexpr float upperLimit = 10000.0f;
            return value > upperLimit ? "inf" : AZStd::string::format(format, value);
        };

        DrawLine(
            AZStd::string::format(
                "FPS %s [%s..%s], %sms/frame, avg over %.1fs",
                ClampedFloatDisplay(averageFPS, "%.1f").c_str(),
                ClampedFloatDisplay(minFPS, "%.0f").c_str(),
                ClampedFloatDisplay(maxFPS, "%.0f").c_str(),
                ClampedFloatDisplay(averageFrameMs, "%.1f").c_str(),
                frameIntervalSeconds),
            AZ::Colors::Yellow);
    }
} // namespace AZ::Render
