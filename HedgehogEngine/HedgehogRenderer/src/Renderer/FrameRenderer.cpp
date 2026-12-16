#include "FrameRenderer.hpp"
#include "Profiler/api/Profiler.hpp"

#include "ResourceRegistry/ResourceRegistry.hpp"
#include "Graph/ColorLut.hpp"

#include "HedgehogRenderer/Graph/EnginePassTypes.hpp"
#include "HedgehogRenderer/Views/ViewCulling.hpp"

#include "HedgehogExtract/api/CameraMath.hpp"

#include "HedgehogCommon/api/EngineRenderAssets.hpp"

#include "HedgehogSettings/api/HedgehogSettings.hpp"
#include "HedgehogSettings/api/ShadowmapingSettings.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include "RHI/api/IRHICommandList.hpp"
#include "RHI/api/IRHIDevice.hpp"
#include "RHI/api/IRHISwapchain.hpp"
#include "RHI/api/IRHISyncPrimitive.hpp"
#include "RHI/api/IRHITexture.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>

namespace Renderer
{
    namespace
    {
        // Pass data and closures for one frame: the shared phase plus a few views.
        constexpr size_t GRAPH_ARENA_BYTES = 256 * 1024;

        constexpr std::string_view GRAPH_DIRECTORY = HedgehogEngine::ENGINE_GRAPH_DIRECTORY;

        void Transition(RHI::IRHICommandList& cmd, RHI::IRHITexture& texture, RHI::ResourceState before,
                        RHI::ResourceState after)
        {
            const RHI::TextureBarrier barrier{ &texture, before, after };
            cmd.Barrier({ &barrier, 1 }, {});
        }
    }

    FrameRenderer::FrameRenderer(RHI::IRHIDevice& device, RHI::IRHISwapchain& swapchain,
                                 const FS::FileSystemManager& fileSystem)
        : m_Device(device)
        , m_Swapchain(swapchain)
        , m_FileSystem(fileSystem)
        , m_Services(device, fileSystem)
        , m_Environment(device)
        , m_Library(m_Registry)
        , m_Instantiator(m_Registry)
        , m_Targets(device, swapchain)
        , m_Views(m_Targets)
        , m_Shared(m_Registry)
    {
        RegisterEnginePassTypes(m_Registry);
        const auto directory = fileSystem.ResolvePhysical(std::string(GRAPH_DIRECTORY));
        if (!directory || !m_Library.RegisterDirectory(*directory))
            LOGERROR("FrameRenderer: the graph directory '", GRAPH_DIRECTORY, "' could not be read.");
        // Every graph in the directory is registered; these are the ones the engine itself needs.
        for (const std::string_view name : HedgehogEngine::SHIPPED_GRAPHS)
        {
            if (!m_Library.Find(name))
                LOGERROR("FrameRenderer: the shipped graph '", name, "' could not be loaded.");
        }

        const RenderTargetResult viewport = m_Targets.Declare(
            { VIEWPORT_TARGET, RHI::Format::R16G16B16A16Unorm, RGSizePolicy::MakeRelativeToSwapchain(1.0f) });
        if (!viewport.Success)
            LOGERROR("FrameRenderer: ", viewport.Message);

        for (auto& runtime : m_Runtimes)
            runtime = std::make_unique<RenderGraphRuntime>(device, GRAPH_ARENA_BYTES);
        m_FrameTimestamps = device.CreateTimestampQueryPool(TIMESTAMPS_PER_SLOT * HedgehogEngine::MAX_FRAMES_IN_FLIGHT);
        if (!m_FrameTimestamps)
            LOGWARNING("FrameRenderer: the GPU's graphics queue has no timestamps; GPU frame times are unavailable.");
        for (FrameSlot& slot : m_Slots)
        {
            slot.Cmd            = device.CreateCommandList();
            slot.Fence          = device.CreateFence(/*signaled=*/true);
            slot.ImageAvailable = device.CreateSemaphore();
        }
        CreateRenderFinishedSemaphores();
    }

    // The owner waits for the device to go idle first, as for every other GPU resource.
    FrameRenderer::~FrameRenderer() = default;

    void FrameRenderer::NotifySwapchainResized()
    {
        m_Targets.NotifySwapchainResized();
        CreateRenderFinishedSemaphores();
    }

    void FrameRenderer::CreateRenderFinishedSemaphores()
    {
        while (m_RenderFinished.size() < m_Swapchain.GetImageCount())
        {
            m_RenderFinished.push_back(m_Device.CreateSemaphore());
        }
    }

    void FrameRenderer::WaitForFrameSlot()
    {
        HH_PROFILE_ZONE("Wait for the GPU");
        m_Slots[m_SlotIndex].Fence->Wait();
    }

    void FrameRenderer::Render(const HX::RenderScene& scene, const HR::ResourceRegistry& resources,
                               const HedgehogSettings::Settings& settings, const UiCallback& ui)
    {
        FrameSlot&     slot       = m_Slots[m_SlotIndex];
        const uint32_t imageIndex = m_Swapchain.AcquireNextImage(*slot.ImageAvailable);
        slot.Fence->Reset();
        slot.Cmd->Reset();
        slot.Cmd->Begin();

        // The slot's fence has signaled, so the timestamps it wrote last time are there to read.
        const uint32_t firstTimestamp = TIMESTAMPS_PER_SLOT * m_SlotIndex;
        if (m_FrameTimestamps)
        {
            const bool passesRead = ReadGpuTimings();
            ReadCommandTimings();
            if (passesRead)
            {
                const std::span<const uint64_t> commandTicks =
                    m_CommandTimingCount > 0 ? std::span<const uint64_t>(m_CommandTicks) : std::span<const uint64_t>();
                BuildGpuTimeline(m_FrameStartTick, m_Runtimes[m_SlotIndex]->GetLastTimedPassNames(), m_PassTicks,
                                 GetLastCommandGpuTimings(), commandTicks, m_FrameTimestamps->GetTickPeriodNs() / 1.0e6,
                                 m_GpuTimeline);
            }
            slot.Cmd->ResetQueries(*m_FrameTimestamps, firstTimestamp, 2);
            slot.Cmd->WriteTimestamp(*m_FrameTimestamps, firstTimestamp);
            m_SlotTimed[m_SlotIndex] = true;
        }

        // This slot's fence has signaled, so every frame up to MAX_FRAMES_IN_FLIGHT ago is complete.
        ++m_FrameNumber;
        std::swap(m_ReportedLastFrame, m_ReportedThisFrame);
        m_ReportedThisFrame.clear();
        const uint64_t completed = m_FrameNumber > HedgehogEngine::MAX_FRAMES_IN_FLIGHT
                                 ? m_FrameNumber - HedgehogEngine::MAX_FRAMES_IN_FLIGHT : 0;
        m_Targets.BeginFrame(m_FrameNumber, completed, imageIndex);
        m_Services.BeginFrame(m_SlotIndex);
        m_Library.Poll();

        const std::vector<View>& views = m_Views.BuildViews(scene);
        FillSceneFrame(scene, resources, settings);

        // Filled completely before any pointer into them is taken.
        m_ViewFrames.clear();
        m_ViewInstances.resize(views.size());
        for (size_t i = 0; i < views.size(); ++i)
        {
            m_ViewFrames.push_back(MakeViewFrame(views[i], m_ViewInstances[i]));
            m_ViewFrames.back().Ui = ui;
        }
        m_ViewContexts.assign(views.size(), GraphFrameContext{});
        m_ViewSampledTargets.resize(views.size());
        m_WrittenTargets.clear();

        // The shadows are fitted to one view's camera, but cast by every scene instance: an object
        // the view culls or hides still shadows what it shows. The scene list holds the skinned
        // instances too; the shared phase splits them out again.
        const View*           shadowView  = SelectShadowView(views);
        const GraphFrameData* shadowFrame = nullptr;
        if (shadowView)
        {
            m_ShadowViewFrame                  = m_ViewFrames[static_cast<size_t>(shadowView - views.data())];
            m_ShadowViewFrame.OpaqueInstances  = m_SceneFrame.OpaqueInstances;
            m_ShadowViewFrame.SkinnedInstances = {};
            m_ShadowViewFrame.OverlayInstances = {};
            shadowFrame                        = &m_ShadowViewFrame;
        }

        const auto& shadowmap = *settings.GetShadowmapSettings();
        SharedPhaseSettings sharedSettings;
        sharedSettings.ShadowAtlasSize  = shadowmap.GetShadowmapSize();
        sharedSettings.ShadowCasterMask = shadowmap.GetShadowCasterMask();
        sharedSettings.Sampling         = { shadowmap.GetDepthBias(), shadowmap.GetSlopeBias(), shadowmap.GetNormalOffset(),
                                            shadowmap.GetPcfRadius(), shadowmap.GetCascadeBlend() };

        RenderGraphRuntime&      graph  = *m_Runtimes[m_SlotIndex];
        const SharedPhaseOutputs shared =
            m_Shared.Declare(graph, m_Services, shadowFrame, scene.Lights, sharedSettings,
                             m_Particles.BuildFrame(scene, [&](const std::string& path) { return resources.FindUiTextureSet(path); }));

        // Only one view presents: the highest priority, the earliest on a tie.
        const View* presenter = nullptr;
        for (const View& view : views)
        {
            if (Presents(view) && (!presenter || view.Desc.Priority > presenter->Desc.Priority))
                presenter = &view;
        }

        PresentSource presented = PresentSource::None;
        for (size_t i = 0; i < views.size(); ++i)
        {
            if (Presents(views[i]) && &views[i] != presenter)
            {
                ReportOnce("FrameRenderer: view " + std::to_string(views[i].Id) + " also targets the presented "
                           "surface; view " + std::to_string(presenter->Id) + " has a higher priority and "
                           "presents (RENDERING.md section 8).");
                continue;
            }
            // The shadow view's camera is the one particles collide with the depth of.
            m_ViewFrames[i].ParticleCollision = &views[i] == shadowView ? m_Particles.GetCollisionDepth() : nullptr;
            const std::optional<PresentSource> source =
                DeclareView(graph, views[i], m_ViewFrames[i], m_ViewContexts[i], shared);
            if (source && &views[i] == presenter)
                presented = *source;
        }

        graph.SetPassTimingEnabled(m_Stats.IsCapturing());
        graph.SetGpuTimestamps(m_FrameTimestamps.get(), firstTimestamp + 2, MAX_TIMED_PASSES + 1);
        graph.SetCommandTimestamps(m_CommandTiming ? m_CommandTimestamps.get() : nullptr,
                                   COMMAND_TIMESTAMPS_PER_SLOT * m_SlotIndex, COMMAND_TIMESTAMPS_PER_SLOT);
        if (!graph.Execute(*slot.Cmd))
            presented = PresentSource::None;
        // The particle buffers start the next frame from where this one left them.
        if (shared.Particles)
        {
            const RGResourceId first = shared.ParticleBuffers.State.Id; // imported in ParticleBuffer order
            std::array<std::optional<RHI::ResourceState>, PARTICLE_BUFFER_COUNT> states{};
            for (size_t i = 0; i < PARTICLE_BUFFER_COUNT; ++i)
                states[i] = graph.GetLastFinalState(first + static_cast<RGResourceId>(i));
            m_Particles.SetFinalStates(states);
        }
        if (graph.IsLastCommandTimingTruncated())
            ReportOnce("FrameRenderer: the frame has more than " + std::to_string(MAX_TIMED_COMMANDS)
                       + " GPU commands; those past them are not timed.");
        m_LastFramePassCount = graph.GetLastExecutedPassCount();
        RecordPassTimings(graph);

        Present(slot, imageIndex, presented);

        m_Targets.EndFrame();
        m_Views.EndFrame();
        m_SlotIndex = (m_SlotIndex + 1) % HedgehogEngine::MAX_FRAMES_IN_FLIGHT;
    }

    // The frame this slot last rendered: its GPU time, and its passes' summed by name (a few dozen
    // passes, so a linear search). The slot's runtime still names the passes it timed then. True
    // when its pass timestamps were read.
    bool FrameRenderer::ReadGpuTimings()
    {
        const uint32_t first = TIMESTAMPS_PER_SLOT * m_SlotIndex;
        if (!m_SlotTimed[m_SlotIndex])
            return false;

        const double msPerTick = m_FrameTimestamps->GetTickPeriodNs() / 1.0e6;
        uint64_t     frame[2]  = {};
        if (m_FrameTimestamps->ReadTimestamps(first, frame))
        {
            m_LastGpuFrameMs = static_cast<double>(frame[1] - frame[0]) * msPerTick;
            m_FrameStartTick = frame[0];
            m_Stats.AddGpuSample("RenderFrame(total)", *m_LastGpuFrameMs);
        }

        const std::span<const std::string> passes = m_Runtimes[m_SlotIndex]->GetLastTimedPassNames();
        m_PassTicks.resize(passes.size() + 1);
        if (passes.empty() || !m_FrameTimestamps->ReadTimestamps(first + 2, m_PassTicks))
            return false;

        m_GpuPassTimingCount = 0;
        for (size_t i = 0; i < passes.size(); ++i)
        {
            const double ms   = static_cast<double>(m_PassTicks[i + 1] - m_PassTicks[i]) * msPerTick;
            const auto   end  = m_LastGpuPassTimings.begin() + static_cast<std::ptrdiff_t>(m_GpuPassTimingCount);
            const auto   same = std::find_if(m_LastGpuPassTimings.begin(), end,
                [&](const GpuPassTiming& timing) { return timing.Name == passes[i]; });
            if (same != end)
            {
                same->GpuMilliseconds += ms;
                continue;
            }
            if (m_GpuPassTimingCount == m_LastGpuPassTimings.size())
                m_LastGpuPassTimings.emplace_back();
            m_LastGpuPassTimings[m_GpuPassTimingCount].Name            = passes[i];
            m_LastGpuPassTimings[m_GpuPassTimingCount].GpuMilliseconds = ms;
            ++m_GpuPassTimingCount;
        }
        for (const GpuPassTiming& timing : GetLastPassGpuTimings())
            m_Stats.AddGpuSample(timing.Name.c_str(), timing.GpuMilliseconds);
        return true;
    }

    void FrameRenderer::SetCommandGpuTiming(bool enabled)
    {
        if (enabled && !m_CommandTimestamps && m_FrameTimestamps)
            m_CommandTimestamps = m_Device.CreateTimestampQueryPool(COMMAND_TIMESTAMPS_PER_SLOT * HedgehogEngine::MAX_FRAMES_IN_FLIGHT);
        m_CommandTiming = enabled && m_CommandTimestamps;
        if (!m_CommandTiming)
            m_CommandTimingCount = 0;
    }

    // The commands this slot's runtime timed when it last ran, with their GPU times.
    void FrameRenderer::ReadCommandTimings()
    {
        const std::span<const GpuCommandTiming> commands = m_Runtimes[m_SlotIndex]->GetLastTimedCommands();
        if (!m_CommandTiming || commands.empty())
        {
            m_CommandTimingCount = 0;
            return;
        }
        m_CommandTicks.resize(commands.size() + 1);
        if (!m_CommandTimestamps->ReadTimestamps(COMMAND_TIMESTAMPS_PER_SLOT * m_SlotIndex, m_CommandTicks))
        {
            m_CommandTimingCount = 0;
            return;
        }
        const double msPerTick = m_CommandTimestamps->GetTickPeriodNs() / 1.0e6;
        m_LastCommandTimings.assign(commands.begin(), commands.end());
        for (size_t i = 0; i < commands.size(); ++i)
            m_LastCommandTimings[i].GpuMilliseconds = static_cast<double>(m_CommandTicks[i + 1] - m_CommandTicks[i]) * msPerTick;
        m_CommandTimingCount = commands.size();
    }

    void FrameRenderer::RecordPassTimings(const RenderGraphRuntime& graph)
    {
        if (!m_Stats.IsCapturing())
            return;
        m_PassTotals.clear();
        for (const RenderGraphRuntime::PassTiming& timing : graph.GetLastPassTimings())
        {
            const auto same = std::find_if(m_PassTotals.begin(), m_PassTotals.end(),
                [&](const RenderGraphRuntime::PassTiming& total) { return total.Name == timing.Name; });
            if (same != m_PassTotals.end())
                same->CpuMilliseconds += timing.CpuMilliseconds;
            else
                m_PassTotals.push_back(timing);
        }
        for (const RenderGraphRuntime::PassTiming& total : m_PassTotals)
            m_Stats.AddSample(total.Name.c_str(), total.CpuMilliseconds);
    }

    void FrameRenderer::FillSceneFrame(const HX::RenderScene& scene, const HR::ResourceRegistry& resources,
                                       const HedgehogSettings::Settings& settings)
    {
        m_Meshes.clear();
        for (size_t i = 0; i < resources.GetMeshCount(); ++i)
        {
            const HR::MeshGeometryInfo& mesh = resources.GetMeshGeometryInfo(i);
            m_Meshes.push_back(mesh.Draw);
        }
        m_MaterialSets.clear();
        for (size_t i = 0; i < resources.GetMaterialCount(); ++i)
            m_MaterialSets.push_back(&resources.GetMaterialDescriptorSet(static_cast<uint32_t>(i)));
        m_TerrainSets.clear();
        for (size_t i = 0; i < resources.GetTerrainSetCount(); ++i)
            m_TerrainSets.push_back(resources.GetTerrainSet(i));

        GraphFrameData frame;
        FillUiFrame(scene, resources, frame);
        // Each view sorts its instances by their materials' alpha modes; the shadow casts every one.
        m_FrameInstances = scene.Instances;
        CollectSceneInstances(scene.Instances, m_SceneInstances);
        frame.OpaqueInstances = m_SceneInstances;
        frame.Meshes          = m_Meshes;
        frame.MaterialSets    = m_MaterialSets;
        frame.TerrainSets     = m_TerrainSets;
        frame.Materials       = resources.GetMaterialDrawInfos();
        if (!m_Meshes.empty())
        {
            // The passes bind these but never write them; the command list API takes them non-const.
            frame.Positions = const_cast<RHI::IRHIBuffer*>(&resources.GetPositionsBuffer());
            frame.TexCoords = const_cast<RHI::IRHIBuffer*>(&resources.GetTexCoordsBuffer());
            frame.Normals   = const_cast<RHI::IRHIBuffer*>(&resources.GetNormalsBuffer());
            frame.Tangents  = const_cast<RHI::IRHIBuffer*>(&resources.GetTangentsBuffer());
            frame.Indices   = const_cast<RHI::IRHIBuffer*>(&resources.GetIndexBuffer());
            frame.Joints    = const_cast<RHI::IRHIBuffer*>(&resources.GetJointsBuffer());
            frame.Weights   = const_cast<RHI::IRHIBuffer*>(&resources.GetWeightsBuffer());
            frame.JointPalette = m_Services.UploadJointPalette(scene.JointMatrices);
        }
        else
        {
            frame.OpaqueInstances = {}; // nothing to draw them from
        }

        for (const HX::RenderLight& light : scene.Lights)
        {
            if (light.CastShadows)
            {
                frame.ShadowLightDirection = light.Direction;
                break;
            }
        }
        const auto& shadowmap          = *settings.GetShadowmapSettings();
        frame.ShadowCascadeCount       = shadowmap.GetCascadesCount();
        frame.ShadowCascadeSplitLambda = shadowmap.GetCascadeSplitLambda();
        frame.Exposure                 = scene.Environment.Present ? scene.Environment.Exposure : 0.0f;
        frame.Environment              = m_Environment.GetForwardEnvironment();
        frame.ColorLut                 = m_ColorLut;
        const HX::RenderPostProcess& post = scene.PostProcess;
        PostProcessSettings&         out  = frame.PostProcess;
        if (post.Present)
        {
            out.Fxaa                 = post.Fxaa;
            out.Ssao                 = post.SsaoEnabled;
            out.SsaoRadius           = post.SsaoRadius;
            out.SsaoIntensity        = post.SsaoIntensity;
            out.SsaoBias             = post.SsaoBias;
            out.Bloom                = post.BloomEnabled;
            out.BloomIntensity       = post.BloomIntensity;
            out.BloomThreshold       = post.BloomThreshold;
            out.BloomKnee            = post.BloomKnee;
            out.ColorLutPath         = post.ColorLutPath;
            out.ColorLutContribution = post.ColorLutContribution;
        }
        else
            out = PostProcessSettings{};
        m_SceneFrame = frame;
    }

    void FrameRenderer::SyncColorLut(const HX::RenderScene& scene, HR::ResourceRegistry& registry)
    {
        if (!m_NeutralLut)
        {
            const std::vector<uint8_t> neutral = MakeNeutralColorLut();
            m_NeutralLut = HR::ResourceRegistry::CreateRgba8Texture(m_Device, neutral.data(), COLOR_LUT_WIDTH,
                                                                    COLOR_LUT_HEIGHT, false);
            m_ColorLut   = m_NeutralLut.get();
        }
        const std::string& path = scene.PostProcess.Present ? scene.PostProcess.ColorLutPath : std::string{};
        if (path == m_ColorLutPath)
            return;
        m_ColorLutPath = path;
        m_ColorLut     = m_NeutralLut.get();
        if (path.empty())
            return;
        // Data, not colour: the shader encodes and decodes around the lookup itself.
        const RHI::IRHITexture& lut = registry.LoadTexture(path, m_Device, m_FileSystem, ContentLoader::TextureEncoding::Data);
        if (IsColorLutSize(lut.GetWidth(), lut.GetHeight()))
            m_ColorLut = &lut;
        else if (m_WarnedLuts.insert(path).second)
            LOGWARNING("[PostProcess] ", path, " is ", lut.GetWidth(), " x ", lut.GetHeight(), ", not a ", COLOR_LUT_WIDTH,
                       " x ", COLOR_LUT_HEIGHT, " colour grading LUT; grading with the neutral LUT.");
    }

    void FrameRenderer::SyncEnvironment(const HX::RenderScene& scene)
    {
        m_Environment.Sync(scene.Environment, m_Device, m_FileSystem);
    }

    void FrameRenderer::SyncUiTextures(const HX::RenderScene& scene, HR::ResourceRegistry& registry)
    {
        registry.SyncUiTextures(scene.UiTextures, m_Device, m_FileSystem);
        // Particle textures load through the same cache and sets.
        registry.SyncUiTextures(m_Particles.GetTexturePaths(), m_Device, m_FileSystem);
    }

    void FrameRenderer::FillUiFrame(const HX::RenderScene& scene, const HR::ResourceRegistry& resources,
                                    GraphFrameData& frame)
    {
        m_UiTextureSets.clear();
        for (const std::string& path : scene.UiTextures)
            m_UiTextureSets.push_back(resources.FindUiTextureSet(path));
        m_UiFontSets.clear();
        for (const uint32_t font : scene.UiFonts)
            m_UiFontSets.push_back(resources.FindUiFontSet(font));

        const GraphPassServices::UiGeometry geometry = m_Services.UploadUiGeometry(scene.Ui);
        frame.UiCommands     = scene.Ui.Commands;
        frame.UiVertices     = geometry.Vertices;
        frame.UiIndices      = geometry.Indices;
        frame.UiTextureSets  = m_UiTextureSets;
        frame.UiFontSets     = m_UiFontSets;
        frame.UiSolidTexture = resources.GetUiSolidTextureSet();
        frame.UiTargetSize   = scene.UiTargetSize;

        // Lines go in pairs: an odd last vertex is dropped.
        const size_t lineVertices  = scene.DebugLines.size() & ~size_t(1);
        frame.DebugLineVertices    = m_Services.UploadDebugLines(std::span(scene.DebugLines).first(lineVertices));
        frame.DebugLineVertexCount = frame.DebugLineVertices ? static_cast<uint32_t>(lineVertices) : 0;
    }

    GraphFrameData FrameRenderer::MakeViewFrame(const View& view, ViewInstances& instances) const
    {
        GraphFrameData frame = m_SceneFrame;
        if (!view.Desc.Camera || view.ResolvedTargets.empty())
            return frame;

        const HX::RenderCamera& camera = *view.Desc.Camera;
        const TargetExtent&     extent = view.ResolvedTargets[0].Extent;
        const float             aspect = static_cast<float>(extent.Width) / static_cast<float>(extent.Height);

        frame.View        = HX::MakeViewMatrix(camera);
        frame.Proj        = HX::MakeProjection(camera, aspect);
        const HM::Vector4& position = camera.WorldMatrix[3]; // the translation column
        frame.EyePosition = HM::Vector3(position.x(), position.y(), position.z());
        if (!m_Meshes.empty())
        {
            // Every instance, the editor layer included: the view's mask decides what it sees, and its
            // camera each one's level of detail.
            const LodView lod{ frame.EyePosition, frame.Proj, m_Meshes };
            CullViewInstances(m_FrameInstances, view.Desc.LayerMask, frame.Proj * frame.View, instances, frame.Materials,
                              &lod);
            frame.OpaqueInstances             = instances.Opaque;
            frame.SkinnedInstances            = instances.Skinned;
            frame.CutoffInstances             = instances.Cutoff;
            frame.SkinnedCutoffInstances      = instances.SkinnedCutoff;
            frame.TransparentInstances        = instances.Transparent;
            frame.SkinnedTransparentInstances = instances.SkinnedTransparent;
            frame.OverlayInstances            = instances.Overlay;
            frame.TerrainInstances            = instances.Terrain;
        }
        // Transparent instances blend back to front.
        SortBackToFront(instances.Transparent, frame.EyePosition);
        SortBackToFront(instances.SkinnedTransparent, frame.EyePosition);
        frame.NearPlane   = camera.NearPlane;
        frame.FarPlane    = camera.FarPlane;
        return frame;
    }

    std::optional<FrameRenderer::PresentSource> FrameRenderer::DeclareView(
        RenderGraphRuntime& graph, const View& view, GraphFrameData& frame, GraphFrameContext& context,
        const SharedPhaseOutputs& shared)
    {
        const GraphAsset* asset = FindOrLoadGraph(view.Desc.GraphName);
        if (!asset)
        {
            const std::string_view reason = m_Library.GetLastError(view.Desc.GraphName);
            ReportOnce("FrameRenderer: view " + std::to_string(view.Id) + " has no usable graph '"
                       + view.Desc.GraphName + "' (" + (reason.empty() ? std::string("no graph by that name")
                                                                          : std::string(reason))
                       + "); it is skipped.");
            return std::nullopt;
        }

        // The targets this view reads, as the views before it wrote them this frame. One not
        // written this frame (its view hidden or dropped) is not sampled.
        std::vector<RGTexture>& sampled = m_ViewSampledTargets[static_cast<size_t>(&frame - m_ViewFrames.data())];
        sampled.clear();
        for (const std::string& read : view.Desc.Reads)
        {
            if (const auto written = m_WrittenTargets.find(read); written != m_WrittenTargets.end())
                sampled.push_back(written->second);
        }
        frame.UiSampledTargets = sampled;
        frame.SceneLights      = shared.SceneLights;
        frame.Shadow           = shared.Shadow;
        frame.Particles        = shared.Particles;
        frame.ParticleBuffers  = shared.ParticleBuffers;
        context           = { &m_Services, &frame };
        graph.SetFrameContext(&context);

        const TargetExtent resultExtent = view.ResolvedTargets[0].Extent;
        const TargetExtent swapchain    = m_Targets.Resolve(RenderTargetRegistry::MAIN_TARGET).Extent;
        graph.SetSizeReferences(resultExtent.Width, resultExtent.Height, swapchain.Width, swapchain.Height);

        // The view's targets, imported so its graph writes them in place.
        PresentSource source = PresentSource::None;
        m_OutputTargets.clear();
        m_OutputContract.clear();
        for (size_t i = 0; i < view.ResolvedTargets.size(); ++i)
        {
            // A graph that cannot write the swapchain's format presents main through the viewport.
            const bool isMain      = view.Desc.Targets[i] == RenderTargetRegistry::MAIN_TARGET;
            const bool viaViewport = isMain && i < asset->Outputs.size()
                                  && asset->Outputs[i].Format != view.ResolvedTargets[i].Format;
            const ResolvedRenderTarget target = viaViewport ? m_Targets.Resolve(VIEWPORT_TARGET)
                                                            : view.ResolvedTargets[i];
            if (target.Status != RenderTargetStatus::Ok)
            {
                ReportOnce("FrameRenderer: view " + std::to_string(view.Id) + ": " + target.Message);
                return std::nullopt;
            }
            if (isMain)
                source = viaViewport ? PresentSource::Viewport : PresentSource::Main;
            else if (view.Desc.Targets[i] == VIEWPORT_TARGET)
                source = PresentSource::Viewport;

            const RGTexture imported = graph.ImportTexture(viaViewport ? VIEWPORT_TARGET : view.Desc.Targets[i],
                                                           target.Format);
            graph.BindImportedTexture(imported, target.Texture);
            m_OutputTargets.push_back(imported);
            // The graph's output is the target itself: relative to the result, or, for main written
            // directly, to the swapchain, which is the same size.
            const RGSizePolicy size = isMain && !viaViewport ? RGSizePolicy::MakeRelativeToSwapchain(1.0f)
                                                             : RGSizePolicy::MakeRelativeToResult(1.0f);
            m_OutputContract.push_back({ target.Format, size });
        }

        const GraphInstantiationResult result = m_Instantiator.Instantiate(*asset, graph, &m_OutputContract,
                                                                           &shared.Imports, &m_OutputTargets);
        if (!result.Success)
        {
            std::string message = "FrameRenderer: view " + std::to_string(view.Id) + " (graph '"
                                + view.Desc.GraphName + "') could not be instantiated:";
            for (const GraphInstantiationError& error : result.Errors)
                message += "\n  " + error.Message;
            ReportOnce(message);
            return std::nullopt;
        }

        // Record what this view wrote, for the views after it that read these targets. Its output
        // slots are the last ones declared.
        const std::vector<RGOutputSlot>& slots = graph.GetDescription().OutputSlots;
        const size_t                     first = slots.size() - asset->Outputs.size();
        for (size_t i = 0; i < asset->Outputs.size() && i < view.Desc.Targets.size(); ++i)
        {
            const RGOutputSlot& slot = slots[first + i];
            if (slot.IsBound)
                m_WrittenTargets[view.Desc.Targets[i]] = RGTexture{ slot.BoundResource, slot.BoundVersion };
        }
        return source;
    }

    void FrameRenderer::Present(FrameSlot& slot, uint32_t imageIndex, PresentSource source)
    {
        RHI::IRHICommandList&      cmd      = *slot.Cmd;
        RHI::IRHITexture&          image    = m_Swapchain.GetTexture(imageIndex);
        const ResolvedRenderTarget viewport = m_Targets.Resolve(VIEWPORT_TARGET);

        if (source == PresentSource::Main)
        {
            // The graph wrote the swapchain image itself and left it a colour attachment.
            Transition(cmd, image, RHI::ResourceState::RenderTarget, RHI::ResourceState::Present);
        }
        else if (source == PresentSource::Viewport && viewport.Status == RenderTargetStatus::Ok)
        {
            // The graph left the viewport as a colour attachment, its last write.
            const RHI::TextureBarrier toCopy[] = {
                { viewport.Texture, RHI::ResourceState::RenderTarget, RHI::ResourceState::CopySrc },
                { &image,           RHI::ResourceState::Undefined,    RHI::ResourceState::CopyDst },
            };
            cmd.Barrier(toCopy, {});
            cmd.CopyTextureToTexture(*viewport.Texture, image);
            Transition(cmd, image, RHI::ResourceState::CopyDst, RHI::ResourceState::Present);
        }
        else
        {
            // Nothing rendered the viewport: present a cleared frame (RENDERING.md section 8).
            ReportOnce("FrameRenderer: no view presented this frame; presenting a cleared frame.");
            RHI::RenderingAttachment clear;
            clear.Texture     = &image;
            clear.LoadOp      = RHI::LoadOp::Clear;
            clear.StoreOp     = RHI::StoreOp::Store;
            clear.Clear.Color = { 0.0f, 0.0f, 0.0f, 1.0f };

            RHI::RenderingInfo info;
            info.ColorAttachments = { clear };
            info.Width            = image.GetWidth();
            info.Height           = image.GetHeight();

            Transition(cmd, image, RHI::ResourceState::Undefined, RHI::ResourceState::RenderTarget);
            cmd.BeginRendering(info);
            cmd.EndRendering();
            Transition(cmd, image, RHI::ResourceState::RenderTarget, RHI::ResourceState::Present);
        }

        if (m_FrameTimestamps)
            cmd.WriteTimestamp(*m_FrameTimestamps, TIMESTAMPS_PER_SLOT * m_SlotIndex + 1);
        cmd.End();
        RHI::IRHISemaphore& renderFinished = *m_RenderFinished[imageIndex];
        m_Device.SubmitCommandList(cmd, { slot.ImageAvailable.get() }, { &renderFinished }, slot.Fence.get());
        m_Swapchain.Present(imageIndex, renderFinished);
    }

    bool FrameRenderer::Presents(const View& view)
    {
        const auto& targets = view.Desc.Targets;
        return std::find(targets.begin(), targets.end(), VIEWPORT_TARGET) != targets.end()
            || std::find(targets.begin(), targets.end(), RenderTargetRegistry::MAIN_TARGET) != targets.end();
    }

    // A problem that persists would otherwise be logged every frame. A message is logged when it was
    // not reported last frame, so an ongoing problem logs once however many others it interleaves
    // with, and one that goes away and comes back logs again.
    void FrameRenderer::ReportOnce(const std::string& message)
    {
        const bool reportedLastFrame = m_ReportedLastFrame.contains(message);
        if (m_ReportedThisFrame.insert(message).second && !reportedLastFrame)
            LOGWARNING(message);
    }

    const GraphAsset* FrameRenderer::FindOrLoadGraph(std::string_view reference)
    {
        return m_Library.FindOrLoad(reference, [this](std::string_view virtualPath)
        {
            return m_FileSystem.ResolvePhysical(std::string(virtualPath));
        });
    }

    bool FrameRenderer::LoadGraph(std::string_view reference)
    {
        return FindOrLoadGraph(reference) != nullptr;
    }
}
