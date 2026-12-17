# RHI (static lib, namespace `RHI`)

The graphics abstraction and the only module that talks to Vulkan. Interfaces in `api/` (`IRHIDevice`,
`IRHICommandList`, `IRHITexture`, `IRHIBuffer`, `IRHIQueryPool`, ...) have no Vulkan dependency, which is what lets
RenderGraphTest fake them. The one backend is `src/Vulkan/` (Volk + VMA). Native handles for integrations (RHIImGui)
are in `api/Vulkan/VulkanNative.hpp`. No ImGui, ever.

Shape and rules:
- **Dynamic rendering and `Barrier()` only**: no render-pass or framebuffer objects. Barriers are explicit
  before/after `ResourceState`s; the render graph derives them. A pass that declares `DepthReadOnly` sets
  `RenderingAttachment::ReadOnly`, so the attachment's layout matches the state the graph put it in.
- The semaphore `Present` waits on belongs to the swapchain **image**, not the frame slot: presentation lets go of it
  only when that image is acquired again.
- Textures: `CopyBufferToTexture(src, dst, TextureRegion)` writes one mip of one layer (a cube face);
  `GenerateMipmaps` blits linearly through every layer (needs `TransferSrc|TransferDst` and a linear-blit format;
  asserts an uncompressed format). `GetMipLevelCount` is constexpr.
- Block-compressed formats (BC1, BC4, BC5, BC7) are sampled only, never render targets. The device **requires**
  `textureCompressionBC`. A region copy of a block format must cover its whole level. `GetMipByteSize` counts whole
  4x4 blocks.
- Compute: `CreateComputePipeline`, `Dispatch`, `DispatchIndirect`, `DrawIndirect`, `FillBuffer` (4-byte words,
  outside rendering). `ResourceState::IndirectArgument` is buffers only.
- `SamplerDesc::Compare` makes a comparison sampler.
- Present mode (`api/PresentMode.hpp`): VSync (FIFO) or NoVSync (Mailbox, else Immediate, else FIFO), chosen by the
  device-free `ChoosePresentMode`; a change applies at the next swapchain creation.
- GPU timestamps: `CreateTimestampQueryPool` returns nullptr when the queue has no timestamp bits (timing is then
  unavailable and nothing else fails). `ReadTimestamps` never waits.
- `BeginScope`/`EndScope` name a pass's steps as `VK_EXT_debug_utils` labels (only with validation layers), shown in
  RenderDoc and Nsight; scope names are literals that outlive the recording.
- `IRHICommandList::GetRecordingList()` returns the real list behind a wrapper (the renderer's `TimedCommandList`);
  anything reaching the native handle must go through it.

Validation: Debug builds enable `VK_LAYER_KHRONOS_validation`; messages go through Logger and are counted in
`api/RHIDiagnostics.hpp`, which `--smoke-test` and `--game-mode` check. Any RHI change needs both runs.

No unit tests by design (needs a device). RenderGraphTest's `TestRHIDoubles.hpp` fakes the interfaces: keep `api/`
free of Vulkan types so it stays possible.
