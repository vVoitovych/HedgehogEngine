include "Dependencies.lua"

-- The vs2022 action writes the VS 2022 toolset (v143). Scripts\SetupWindows2026.bat passes
-- --msvc-toolset=v145 so the same projects build with Visual Studio 2026's toolset instead.
newoption {
   trigger     = "msvc-toolset",
   value       = "TOOLSET",
   description = "MSVC platform toolset to write into the projects, e.g. v145 for Visual Studio 2026"
}

workspace "HedgehogEngine"
   architecture "x64"
   configurations { "Debug", "Release" }
   startproject "Editor"
   staticruntime "off"

   if _OPTIONS["msvc-toolset"] then
      toolset ("msc-" .. _OPTIONS["msvc-toolset"])
   end

   filter "system:windows"
      buildoptions {  }

OutputDir = "%{cfg.system}-%{cfg.architecture}/%{cfg.buildcfg}"

-- Every executable and DLL of a configuration builds into one directory, so each program finds
-- the DLLs it links next to itself with no copy step. Static libraries and object files stay
-- per project under Intermediates: they are build inputs, never loaded at runtime.
BinariesDir      = _MAIN_SCRIPT_DIR .. "/Binaries/" .. OutputDir
IntermediatesDir = _MAIN_SCRIPT_DIR .. "/Binaries/Intermediates/" .. OutputDir .. "/%{prj.name}"
VulkanSDK = os.getenv("VULKAN_SDK")

group "ThirdParty"
   include "ThirdParty/glfw/Build-glfw.lua"
	include "ThirdParty/ImGui/Build-ImGui.lua"
   include "ThirdParty/ImGuiNodeEditor/Build-ImGuiNodeEditor.lua"
   include "ThirdParty/ImGuizmo/Build-ImGuizmo.lua"
   include "ThirdParty/tinyfiledialogs/Build-tinyfiledialogs.lua"
   include "ThirdParty/YamlCpp/Build-YamlCpp.lua"
   include "ThirdParty/Lua/Build-Lua.lua"
   include "ThirdParty/Tracy/Build-Tracy.lua"
   include "ThirdParty/miniaudio/Build-miniaudio.lua"
   include "ThirdParty/Jolt/Build-Jolt.lua"
   include "ThirdParty/meshoptimizer/Build-meshoptimizer.lua"
   include "ThirdParty/bc7enc/Build-bc7enc.lua"
   include "ThirdParty/RecastNavigation/Build-RecastNavigation.lua"
   include "ThirdParty/ufbx/Build-ufbx.lua"

group ""

group "Test"
   include "HedgehogEngine/HedgehogEngine/tests/Build-HedgehogEngineTest.lua"
   include "HedgehogEngine/HedgehogRenderer/tests/Build-RenderGraphTest.lua"
   include "HedgehogEngine/HedgehogWindow/tests/Build-HedgehogWindowTest.lua"
   include "HedgehogEngine/HedgehogSettings/tests/Build-HedgehogSettingsTest.lua"
   include "Tools/Cooker/tests/Build-CookerTest.lua"
   include "ContentLoader/tests/Build-ContentLoaderTest.lua"
   include "Editor/tests/Build-EditorTest.lua"
   include "ECS/tests/Build-ECSTest.lua"
   include "EcsSerialization/tests/Build-EcsSerializationTest.lua"
   include "HedgehogMathTest/Build-HedgehogMathTest.lua"
   include "FileSystem/tests/Build-FileSystemTest.lua"
   include "HedgehogExtract/tests/Build-HedgehogExtractTest.lua"
   include "HedgehogScripting/tests/Build-ScriptingTest.lua"
   include "HedgehogLuaDebug/tests/Build-LuaDebugTest.lua"
   include "HedgehogAnimation/tests/Build-AnimationTest.lua"
   include "HedgehogUI/tests/Build-UiTest.lua"
   include "HedgehogInput/tests/Build-InputTest.lua"
   include "HedgehogAudio/tests/Build-AudioTest.lua"
   include "HedgehogPhysics/tests/Build-PhysicsTest.lua"
   include "HedgehogNavigation/tests/Build-NavigationTest.lua"
   include "Logger/tests/Build-LoggerTest.lua"
   include "Profiler/tests/Build-ProfilerTest.lua"
   include "Game/tests/Build-GameTest.lua"

group ""

include "HedgehogEngine/RHI/Build-RHI.lua"
include "HedgehogEngine/RHIImGui/Build-RHIImGui.lua"

include "HedgehogEngine/HedgehogCommon/Build-HedgehogCommon.lua"
include "HedgehogEngine/HedgehogEngine/Build-HedgehogEngine.lua"
include "HedgehogEngine/HedgehogRenderer/Build-HedgehogRenderer.lua"
include "HedgehogEngine/HedgehogWindow/Build-HedgehogWindow.lua"
include "HedgehogEngine/HedgehogSettings/Build-HedgehogSettings.lua"

include "Editor/Build-Editor.lua"
include "Game/Build-Game.lua"
include "Tools/CookerCore/Build-CookerCore.lua"
include "Tools/Cooker/Build-Cooker.lua"
include "ContentLoader/Build-ContentLoader.lua"
include "DialogueWindows/Build-DialogueWindows.lua"
include "ECS/Build-ECS.lua"
include "EcsSerialization/Build-EcsSerialization.lua"

include "HedgehogMath/Build-HedgehogMath.lua"
include "Logger/Build-Logger.lua"
include "Profiler/Build-Profiler.lua"
include "FileSystem/Build-FileSystem.lua"

include "HedgehogExtract/Build-HedgehogExtract.lua"

include "HedgehogScripting/Build-HedgehogScripting.lua"

include "HedgehogLuaDebug/Build-HedgehogLuaDebug.lua"

include "HedgehogRuntime/Build-HedgehogRuntime.lua"

include "HedgehogAnimation/Build-HedgehogAnimation.lua"

include "HedgehogUI/Build-HedgehogUI.lua"

include "HedgehogInput/Build-HedgehogInput.lua"


include "HedgehogAudio/Build-HedgehogAudio.lua"
include "HedgehogPhysics/Build-HedgehogPhysics.lua"
include "HedgehogNavigation/Build-HedgehogNavigation.lua"