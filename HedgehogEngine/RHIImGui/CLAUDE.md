# RHIImGui (static lib)

ImGui's Vulkan renderer on the RHI (`RHIImGui::IGuiRenderer`), used **only by the Editor**. It renders into any
texture of one colour format with dynamic rendering, reaching Vulkan through `RHI/api/Vulkan/VulkanNative.hpp`.

With ImGui viewports on, ImGui's backend also creates and presents its own OS windows (a surface and swapchain each,
on the device's graphics queue, waiting for the GPU as it creates, resizes or destroys one). `GuiRendererDesc::
ColorFormat` is asked of those surfaces first, so colours converted for the sRGB main swapchain look the same there.

Nothing in HedgehogRenderer or RHI may include ImGui; this module is the only bridge.
