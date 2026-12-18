#pragma once

#include "Environment/EnvironmentResources.hpp"
#include "Particles/ParticleResources.hpp"
#include "GraphPasses/GraphPassServices.hpp"
#include "Profiling/FrameStats.hpp"

#include "HedgehogRenderer/Frame/SharedPhase.hpp"
#include "HedgehogRenderer/Graph/GpuPassTiming.hpp"
#include "HedgehogRenderer/Graph/GpuTimeline.hpp"
#include "HedgehogRenderer/Graph/GraphDiagnostics.hpp"
#include "HedgehogRenderer/Graph/GraphAssetLibrary.hpp"
#include "HedgehogRenderer/Graph/GraphInstantiator.hpp"
#include "HedgehogRenderer/Graph/PassBuilderRegistry.hpp"
#include "HedgehogRenderer/Graph/RenderGraphRuntime.hpp"
#include "HedgehogRenderer/Targets/RenderTargetRegistry.hpp"
#include "HedgehogRenderer/Views/ViewCulling.hpp"
#include "HedgehogRenderer/Views/ViewManager.hpp"

#include "HedgehogCommon/api/RendererSettings.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace RHI
{
    class IRHICommandList;
    class IRHIFence;
    class IRHISemaphore;
}

namespace HR
{
    class ResourceRegistry;
}

namespace HedgehogSettings
{
    class Settings;
}

namespace Renderer
{
    // The render-graph frame (RENDERING.md section 3.1), behind Renderer::RenderFrame. It owns
    // everything the new path adds: the pass services, the shipped graph assets, the render-target
    // registry and the views, the shared phase, and per frame in flight a RenderGraphRuntime (so a
    // pooled transient is never reused while an earlier frame may still be reading it) and the
    // frame's command list, fence and semaphores.
    //
    // One frame: WaitForFrameSlot (the slot's fence), then Render: acquire, build and order the
    // views, declare the shared phase and then each view's graph into this slot's runtime, execute
    // it as one recorded stream, blit the viewport target to the swapchain, submit and present.
    // Renderer::RenderFrame recreates the swapchain between the two when the window was resized.
    //
    // A view whose graph writes the swapchain's format (the editor's result view) renders into
    // "main" directly. One whose graph does not (a camera with the game graph, as in a game build)
    // renders into the viewport, which the frame blits to the swapchain. Only one view may present:
    // when several target main or the viewport, the highest priority one renders and the others are
    // skipped with a warning (RENDERING.md section 8).
    //
    // A view's Ui pass samples the targets it reads (ViewDesc::Reads) as written earlier in the
    // frame, so a composite such as the editor's result view is ordered after the views it shows.
    class FrameRenderer
    {
    public:
        // The target the editor's view renders into and the frame presents, until a UI pass
        // composites the editor's panels into "main".
        static constexpr const char* VIEWPORT_TARGET = "viewport";

        FrameRenderer(RHI::IRHIDevice& device, RHI::IRHISwapchain& swapchain, const FS::FileSystemManager& fileSystem);
        ~FrameRenderer();

        FrameRenderer(const FrameRenderer&)            = delete;
        FrameRenderer& operator=(const FrameRenderer&) = delete;
        FrameRenderer(FrameRenderer&&)                 = delete;
        FrameRenderer& operator=(FrameRenderer&&)      = delete;

        ViewManager& GetViewManager() { return m_Views; }

        // Gives the resource registry the forward shader's material layout (set 1).
        void ProvideMaterialLayout(HR::ResourceRegistry& registry)
        {
            m_Services.ProvideMaterialLayout(m_Device, registry);
        }
        void ProvideTerrainLayout(HR::ResourceRegistry& registry)
        {
            m_Services.ProvideTerrainLayout(m_Device, registry);
        }

        // Gives the resource registry the GameUi shader's texture layout (set 0).
        void ProvideUiTextureLayout(HR::ResourceRegistry& registry) { m_Services.ProvideUiTextureLayout(registry); }

        // Loads the textures scene's UI draws with that the registry does not have yet.
        void SyncUiTextures(const HX::RenderScene& scene, HR::ResourceRegistry& registry);

        // Makes scene's colour grading LUT the one ToneMap reads: its file through the registry's
        // cache, or the neutral LUT without one, or (one warning) for one of another size.
        void SyncColorLut(const HX::RenderScene& scene, HR::ResourceRegistry& registry);

        // Makes scene's environment the one the forward passes light with, baking its map the first
        // time its path is seen.
        void SyncEnvironment(const HX::RenderScene& scene);

        // Takes the catalog's changed particle effects, then gives each of scene's emitter instances
        // its place in the particle pool.
        void SyncParticleEffects(const HedgehogEngine::IResourceCatalog& catalog) { m_Particles.SyncEffects(catalog); }
        void SyncParticles(const HX::RenderScene& scene) { m_Particles.Sync(scene, m_Device); }

        // The swapchain was recreated; "main" and swapchain-relative targets follow at this
        // frame's end.
        void NotifySwapchainResized();

        // Blocks until the GPU has finished the frame that last used this frame slot, so its command
        // list, semaphores, runtime and uniforms can be reused.
        void WaitForFrameSlot();

        // Everything after the fence wait: acquire, build, execute, submit and present, then move to
        // the next frame slot. ui is what any Ui pass records into its target.
        void Render(const HX::RenderScene& scene, const HR::ResourceRegistry& resources,
                    const HedgehogSettings::Settings& settings, const UiCallback& ui);

        // A declared target's texture, for the application to show; nullptr while it is unknown or
        // zero-area. Changes only at the end of a frame that resized it.
        RHI::IRHITexture* FindTargetTexture(std::string_view name) const { return m_Targets.Resolve(name).Texture; }
        RenderTargetResult DeclareTarget(const RenderTargetDesc& desc) { return m_Targets.Declare(desc); }
        RenderTargetResult ResizeTarget(std::string_view name, uint32_t width, uint32_t height)
        {
            return m_Targets.RequestResize(name, width, height);
        }

        // How many passes the last frame executed, across every view.
        size_t GetLastFramePassCount() const { return m_LastFramePassCount; }

        // How long the GPU took over the newest frame it has finished (MAX_FRAMES_IN_FLIGHT behind
        // the CPU), first timestamp to last; nullopt until one has, or when the device has no
        // timestamps.
        std::optional<double> GetLastGpuFrameMs() const { return m_LastGpuFrameMs; }
        // Each pass's GPU time in that frame, summed by name over the views that ran it, in the
        // order the passes first ran; empty until then, or without timestamps.
        std::span<const GpuPassTiming> GetLastPassGpuTimings() const
        {
            return { m_LastGpuPassTimings.data(), m_GpuPassTimingCount };
        }
        // That frame's passes (one per run), their scopes and commands on one timeline.
        std::span<const GpuTimelineEvent> GetLastGpuTimeline() const { return m_GpuTimeline; }

        // Times each GPU command (a draw, barrier, copy, blit or mipmap generation) from the next
        // frame on; turning it on first makes a second timestamp pool, kept until the renderer goes.
        // Does nothing without timestamps.
        void SetCommandGpuTiming(bool enabled);
        bool IsCommandGpuTiming() const { return m_CommandTiming; }
        // The commands of the newest frame the GPU has finished, in recorded order, each with its
        // GPU time; empty while command timing is off, or until a timed frame has finished.
        std::span<const GpuCommandTiming> GetLastCommandGpuTimings() const
        {
            return { m_LastCommandTimings.data(), m_CommandTimingCount };
        }

        const std::vector<std::string>& GetGraphNames() const { return m_Library.GetNames(); }
        const GraphAssetLibrary&        GetGraphLibrary() const { return m_Library; }
        const PassBuilderRegistry&      GetPassTypes() const { return m_Registry; }
        std::vector<GraphDiagnostic>    DiagnoseGraph(const GraphAsset& asset) const
        {
            return DiagnoseGraphAsset(asset, m_Registry, m_Device);
        }
        // Registers a graph file reference ahead of its first use; true if it has a usable asset.
        bool LoadGraph(std::string_view reference);

        // CPU timings for the Editor's --benchmark: while capturing, each frame adds one sample per
        // graph pass name (summed over the views that ran it) besides the Renderer's own zones.
        FrameStats& GetFrameStats() { return m_Stats; }

    private:
        void           RecordPassTimings(const RenderGraphRuntime& graph);
        void           FillSceneFrame(const HX::RenderScene& scene, const HR::ResourceRegistry& resources,
                                      const HedgehogSettings::Settings& settings);
        // The game UI: its texture sets, its geometry uploaded into this frame slot, its commands.
        void           FillUiFrame(const HX::RenderScene& scene, const HR::ResourceRegistry& resources,
                                   GraphFrameData& frame);
        // The view's frame: its camera, and the instances its layer mask and frustum keep.
        GraphFrameData MakeViewFrame(const View& view, ViewInstances& instances) const;
        // What the presenting view wrote: main directly, the viewport, or nothing that presents.
        enum class PresentSource
        {
            None,
            Main,
            Viewport,
        };

        std::optional<PresentSource> DeclareView(RenderGraphRuntime& graph, const View& view,
                                                 GraphFrameData& frame, GraphFrameContext& context,
                                                 const SharedPhaseOutputs& shared);
        // One frame in flight's command list and synchronization objects.
        struct FrameSlot
        {
            std::unique_ptr<RHI::IRHICommandList> Cmd;
            std::unique_ptr<RHI::IRHIFence>       Fence; // created signaled: the first wait returns
            std::unique_ptr<RHI::IRHISemaphore>   ImageAvailable;
        };

        void Present(FrameSlot& slot, uint32_t imageIndex, PresentSource source);
        // One per swapchain image; a swapchain may be recreated with more of them.
        void CreateRenderFinishedSemaphores();
        static bool    Presents(const View& view);
        void           ReportOnce(const std::string& message);

        // The graph a view names, registering a file reference on first use.
        const GraphAsset* FindOrLoadGraph(std::string_view reference);

        RHI::IRHIDevice&            m_Device;
        RHI::IRHISwapchain&         m_Swapchain;
        const FS::FileSystemManager& m_FileSystem; // reads virtual graph paths; outlives m_Library

        GraphPassServices    m_Services;
        EnvironmentResources m_Environment;

        std::unique_ptr<RHI::IRHITexture> m_NeutralLut;
        const RHI::IRHITexture*           m_ColorLut = nullptr;
        std::string                       m_ColorLutPath;
        std::unordered_set<std::string>   m_WarnedLuts;
        ParticleResources    m_Particles;
        PassBuilderRegistry  m_Registry;
        GraphAssetLibrary    m_Library;
        GraphInstantiator    m_Instantiator;
        RenderTargetRegistry m_Targets;
        ViewManager          m_Views;
        SharedPhase          m_Shared;

        std::array<std::unique_ptr<RenderGraphRuntime>, HedgehogEngine::MAX_FRAMES_IN_FLIGHT> m_Runtimes;
        std::array<FrameSlot, HedgehogEngine::MAX_FRAMES_IN_FLIGHT>                          m_Slots;
        uint32_t                                                                             m_SlotIndex = 0;
        // Signaled by the frame that draws a swapchain image and waited on by its presentation, so it
        // is free again only when that image is next acquired, not when the frame slot's fence signals.
        std::vector<std::unique_ptr<RHI::IRHISemaphore>> m_RenderFinished;

        // Rebuilt every frame, reused so steady-state frames allocate little.
        GraphFrameData                           m_SceneFrame; // what every view shares
        std::span<const HX::RenderInstance>      m_FrameInstances; // the scene's, during Render only
        std::vector<HX::RenderInstance>          m_SceneInstances; // all but the editor layer
        std::vector<ViewInstances>               m_ViewInstances;  // per view, culled
        GraphFrameData                           m_ShadowViewFrame; // the shadow view, unculled
        std::vector<MeshDrawRange>               m_Meshes;
        std::vector<const RHI::IRHIDescriptorSet*> m_MaterialSets;
        std::vector<const RHI::IRHIDescriptorSet*> m_TerrainSets; // by terrain index
        std::vector<const RHI::IRHIDescriptorSet*> m_UiTextureSets; // per RenderScene::UiTextures entry
        std::vector<const RHI::IRHIDescriptorSet*> m_UiFontSets;    // per RenderScene::UiFonts entry
        std::vector<GraphFrameData>              m_ViewFrames;
        std::vector<GraphFrameContext>           m_ViewContexts;
        std::vector<RGTexture>                   m_OutputTargets;
        std::vector<GraphOutputRequirement>      m_OutputContract;
        std::vector<std::vector<RGTexture>>      m_ViewSampledTargets;
        std::unordered_map<std::string, RGTexture> m_WrittenTargets; // this frame: target -> newest version

        size_t m_LastFramePassCount = 0;

        // Per frame slot TIMESTAMPS_PER_SLOT timestamps: the start and end of its command list,
        // then its graph's passes (RenderGraphRuntime::SetGpuTimestamps); null without timestamp
        // support.
        static constexpr uint32_t MAX_TIMED_PASSES    = 128;
        static constexpr uint32_t TIMESTAMPS_PER_SLOT = 2 + MAX_TIMED_PASSES + 1;
        bool                      ReadGpuTimings(); // the current slot's, after its fence
        void                      ReadCommandTimings(); // likewise, its commands'

        std::unique_ptr<RHI::IRHIQueryPool>                         m_FrameTimestamps;
        std::vector<uint64_t>                                       m_PassTicks;    // the last frame read's
        std::vector<uint64_t>                                       m_CommandTicks; // likewise, its commands'
        uint64_t                                                    m_FrameStartTick = 0;
        std::vector<GpuTimelineEvent>                               m_GpuTimeline;
        std::vector<GpuPassTiming>                                  m_LastGpuPassTimings; // the first m_GpuPassTimingCount
        size_t                                                      m_GpuPassTimingCount = 0;
        std::array<bool, HedgehogEngine::MAX_FRAMES_IN_FLIGHT>      m_SlotTimed{};
        std::optional<double>                                       m_LastGpuFrameMs;

        // Command timing (SetCommandGpuTiming): per frame slot COMMAND_TIMESTAMPS_PER_SLOT
        // timestamps, the start, then one after each of up to MAX_TIMED_COMMANDS commands.
        static constexpr uint32_t MAX_TIMED_COMMANDS          = 4096;
        static constexpr uint32_t COMMAND_TIMESTAMPS_PER_SLOT = MAX_TIMED_COMMANDS + 1;
        bool                                m_CommandTiming = false;
        std::unique_ptr<RHI::IRHIQueryPool> m_CommandTimestamps;
        std::vector<GpuCommandTiming>       m_LastCommandTimings; // the first m_CommandTimingCount
        size_t                              m_CommandTimingCount = 0;

        FrameStats                                 m_Stats;
        std::vector<RenderGraphRuntime::PassTiming> m_PassTotals; // this frame's, by pass name

        uint64_t    m_FrameNumber = 0;
        // ReportOnce(): the messages reported in the previous frame and so far in this one.
        std::unordered_set<std::string> m_ReportedLastFrame;
        std::unordered_set<std::string> m_ReportedThisFrame;
    };
}
