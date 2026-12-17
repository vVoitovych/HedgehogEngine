#pragma once

#include "RHITypes.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace RHI
{

class IRHIBuffer;
class IRHITexture;
class IRHIPipeline;
class IRHIDescriptorSet;
class IRHIQueryPool;

// One attachment for BeginRendering (Vulkan 1.3 dynamic rendering): a texture view plus its
// load/store/clear behaviour. The caller transitions Texture into RenderTarget / DepthWrite (DepthRead
// when ReadOnly) with Barrier() beforehand.
struct RenderingAttachment
{
    const IRHITexture* Texture = nullptr;
    RHI::LoadOp         LoadOp  = RHI::LoadOp::Load;
    RHI::StoreOp         StoreOp = RHI::StoreOp::Store;
    ClearValue            Clear   = {};
    // Depth only: tested against but never written. The texture must be in ResourceState::DepthRead,
    // LoadOp must be Load, StoreOp is ignored and the pipelines bound must not write depth.
    bool                  ReadOnly = false;
};

struct RenderingInfo
{
    std::vector<RenderingAttachment>   ColorAttachments;
    std::optional<RenderingAttachment> DepthAttachment;
    uint32_t                           Width  = 0;
    uint32_t                           Height = 0;
};

// One entry in a Barrier() call. Before/After are states, never raw layouts — the backend
// derives the layout, pipeline stage and access mask from each. Range defaulted covers the
// whole resource.
struct TextureBarrier
{
    IRHITexture*             Texture = nullptr;
    RHI::ResourceState        Before  = RHI::ResourceState::Undefined;
    RHI::ResourceState        After   = RHI::ResourceState::Undefined;
    TextureSubresourceRange    Range   = {};
};

struct BufferBarrier
{
    IRHIBuffer*        Buffer = nullptr;
    RHI::ResourceState Before  = RHI::ResourceState::Undefined;
    RHI::ResourceState After   = RHI::ResourceState::Undefined;
    size_t             Offset  = 0;
    size_t             Size    = WHOLE_BUFFER_SIZE;
};

class IRHICommandList
{
public:
    virtual ~IRHICommandList() = default;

    IRHICommandList(const IRHICommandList&)            = delete;
    IRHICommandList& operator=(const IRHICommandList&) = delete;
    IRHICommandList(IRHICommandList&&)                 = delete;
    IRHICommandList& operator=(IRHICommandList&&)      = delete;

    // ── Lifecycle ─────────────────────────────────────────────────────────────

    // Reset the underlying command buffer so it can be re-recorded.
    virtual void Reset() = 0;

    // Begin recording.
    // oneTimeSubmit: hint that this recording will be submitted exactly once
    // (enables driver optimisations; use for immediate/upload commands).
    virtual void Begin(bool oneTimeSubmit = false) = 0;

    virtual void End() = 0;

    // ── Dynamic rendering (VK_KHR_dynamic_rendering / Vulkan 1.3 core) ─────────

    // Attachments are texture views passed directly; there are no render-pass or framebuffer
    // objects. A pipeline bound inside must have been created with matching GraphicsPipelineDesc
    // attachment formats.
    virtual void BeginRendering(const RenderingInfo& renderingInfo) = 0;

    virtual void EndRendering() = 0;

    // ── Pipeline state ────────────────────────────────────────────────────────

    virtual void BindPipeline(const IRHIPipeline& pipeline) = 0;

    virtual void SetViewport(const Viewport& viewport) = 0;
    virtual void SetScissor(const Scissor& scissor)    = 0;

    // ── Resource binding ──────────────────────────────────────────────────────

    // buffers.size() == offsets.size()
    virtual void BindVertexBuffers(uint32_t                          firstBinding,
                                   const std::vector<IRHIBuffer*>&  buffers,
                                   const std::vector<size_t>&       offsets) = 0;

    virtual void BindIndexBuffer(const IRHIBuffer& buffer,
                                 IndexType         type,
                                 size_t            offset = 0) = 0;

    virtual void BindDescriptorSet(const IRHIPipeline&      pipeline,
                                   uint32_t                 setIndex,
                                   const IRHIDescriptorSet& set) = 0;

    virtual void PushConstants(const IRHIPipeline& pipeline,
                                ShaderStage         stages,
                                uint32_t            offset,
                                uint32_t            size,
                                const void*         data) = 0;

    // ── Draw calls ────────────────────────────────────────────────────────────

    virtual void Draw(uint32_t vertexCount,
                      uint32_t instanceCount = 1,
                      uint32_t firstVertex   = 0,
                      uint32_t firstInstance = 0) = 0;

    virtual void DrawIndexed(uint32_t indexCount,
                              uint32_t instanceCount = 1,
                              uint32_t firstIndex    = 0,
                              int32_t  vertexOffset  = 0,
                              uint32_t firstInstance = 0) = 0;

    // drawCount non-indexed draws whose arguments (VkDrawIndirectCommand: vertex count, instance
    // count, first vertex, first instance; four uint32) start at offset in buffer, stride bytes apart.
    // The buffer has IndirectBuffer usage and is in IndirectArgument state.
    virtual void DrawIndirect(const IRHIBuffer& buffer,
                              size_t            offset,
                              uint32_t          drawCount,
                              uint32_t          stride) = 0;

    // ── Compute (outside rendering, with a compute pipeline bound) ────────────

    virtual void Dispatch(uint32_t groupCountX, uint32_t groupCountY = 1, uint32_t groupCountZ = 1) = 0;

    // A dispatch whose three uint32 group counts are read from buffer at offset (IndirectBuffer
    // usage, IndirectArgument state).
    virtual void DispatchIndirect(const IRHIBuffer& buffer, size_t offset) = 0;

    // ── Transfer / barrier ────────────────────────────────────────────────────

    // Batches any number of texture and buffer transitions into a single synchronization2
    // vkCmdPipelineBarrier2 call, access-based (ResourceState) rather than raw layouts. The only
    // transition mechanism (RENDERING.md section 5.3).
    virtual void Barrier(std::span<const TextureBarrier> textureBarriers,
                         std::span<const BufferBarrier>  bufferBarriers) = 0;

    virtual void CopyBufferToBuffer(const IRHIBuffer& src,
                                    IRHIBuffer&       dst,
                                    size_t            srcOffset,
                                    size_t            dstOffset,
                                    size_t            size) = 0;

    // Writes value into every 4-byte word of size bytes of buffer from offset (both multiples of 4;
    // size WHOLE_BUFFER_SIZE runs to the end), outside rendering; the buffer is in CopyDst state.
    virtual void FillBuffer(IRHIBuffer& buffer, size_t offset, size_t size, uint32_t value) = 0;

    // Copies the entire buffer content into the texture (assumes staging → GPU).
    virtual void CopyBufferToTexture(const IRHIBuffer& src,
                                     IRHITexture&      dst) = 0;

    // Copies tightly packed texels from region.BufferOffset into one mip level of one array layer
    // (a cube face), which must be in CopyDst.
    virtual void CopyBufferToTexture(const IRHIBuffer&    src,
                                     IRHITexture&         dst,
                                     const TextureRegion& region) = 0;

    // Fills every mip level after the first by halving the one before with a linear blit, in every
    // array layer. Every level must be in CopyDst with level 0 written, and the texture created with
    // TransferSrc and TransferDst usage in a format that can be blitted linearly; afterwards every
    // level is in ShaderResource.
    virtual void GenerateMipmaps(IRHITexture& texture) = 0;

    // Blits src into dst using linear filtering (handles size mismatch).
    // Both textures must already be in TransferSrc / TransferDst layout respectively.
    virtual void CopyTextureToTexture(const IRHITexture& src,
                                      IRHITexture&       dst) = 0;

    // ── Queries ───────────────────────────────────────────────────────────────

    // Makes queries first .. first + count - 1 writable again; outside rendering, before they are
    // written in this or a later submission.
    virtual void ResetQueries(IRHIQueryPool& pool, uint32_t first, uint32_t count) = 0;

    // Writes the GPU's clock into the query once every command recorded before it has finished.
    virtual void WriteTimestamp(IRHIQueryPool& pool, uint32_t index) = 0;

    // ── Scopes ────────────────────────────────────────────────────────────────

    // Names the commands recorded until the matching EndScope (a step of a pass: a cascade, the
    // opaque draws), for debuggers and the renderer's GPU timing. Scopes nest; name must outlive
    // the recording. Nothing by default.
    virtual void BeginScope(const char* /*name*/) {}
    virtual void EndScope() {}

    // The list commands really go into: this one, or the one a wrapper (a renderer's command
    // timer) forwards to, so a backend's native handle is found through a wrapper too.
    [[nodiscard]] virtual const IRHICommandList& GetRecordingList() const { return *this; }

protected:
    IRHICommandList() = default;
};

} // namespace RHI
