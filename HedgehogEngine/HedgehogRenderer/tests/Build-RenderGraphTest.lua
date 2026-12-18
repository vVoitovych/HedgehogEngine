project "RenderGraphTest"
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++20"

    -- The render graph (RGTypes/GraphDescription/GraphBuilder/RGPassBuilder/GraphCompiler/
    -- FrameArena/ResourcePool/RenderGraphRuntime) has no ImGui, GLFW or window dependency of
    -- its own — only RHI's header-only enums/structs (RHI::Format, IRHIDevice/IRHITexture as
    -- pure interfaces — a device is never instantiated here), Logger and Profiler. Compiling its sources
    -- directly, rather than linking the full HedgehogRenderer static lib, keeps this test
    -- genuinely headless: no Vulkan SDK, no GLFW, no ImGui, and only a few DLLs to load (FileSystem
    -- for the graph library's mounted files). The graph
    -- asset parser adds yaml-cpp, a static lib, so that stays true.
    files
    {
        "**.hpp", "**.cpp",
        "../api/HedgehogRenderer/Graph/**.hpp",
        "../src/Graph/**.cpp",
        "../api/HedgehogRenderer/Targets/**.hpp",
        "../src/Targets/**.cpp",
        "../api/HedgehogRenderer/Views/**.hpp",
        "../src/Views/**.cpp",
        "../api/HedgehogRenderer/Frame/**.hpp",
        "../src/Frame/**.cpp",
        "../src/ResourceRegistry/SkinningStreams.hpp",
        "../src/ResourceRegistry/SkinningStreams.cpp",
        "../src/ResourceRegistry/TangentStream.hpp",
        "../src/ResourceRegistry/TangentStream.cpp",
        "../src/ResourceRegistry/MaterialUniform.hpp",
        "../src/ResourceRegistry/MaterialUniform.cpp",
        "../src/ResourceRegistry/TerrainUniform.hpp",
        "../src/ResourceRegistry/TerrainUniform.cpp",
        "../src/Pipeline/ComputeShaderFile.hpp",
        "../src/Pipeline/ComputeShaderFile.cpp",
        "../src/Particles/**.hpp",
        "../src/Particles/**.cpp"
    }

    includedirs
    {
        "../../../ThirdParty",
        "../../../",  -- so "Logger/api/..." resolves
        "../..",      -- so "RHI/api/..." resolves
        "../api",     -- so "HedgehogRenderer/Graph/..." resolves
        "%{IncludeDir.yaml_cpp}",
        "."
    }

    defines
    {
        "YAML_CPP_STATIC_DEFINE",
        -- The shipped graph assets, which the equivalence tests load straight from the source tree.
        -- Absolute, resolved at generation time: %{wks.location} would be emitted relative to the
        -- project file, which is not where the test runs from.
        'HH_GRAPH_ASSET_DIR="' .. path.getabsolute("../assets/Graphs") .. '"'
    }

    -- HedgehogMath (a DLL, built into the same output directory) for the RenderScene the
    -- view tests build views from.
    links { "Logger", "Profiler", "yaml-cpp", "HedgehogMath", "FileSystem" }

    targetdir (BinariesDir)
    objdir    (IntermediatesDir)

    filter "system:windows"
        systemversion "latest"

    filter "configurations:Debug"
        defines  { "DEBUG" }
        runtime  "Debug"
        symbols  "On"

    filter "configurations:Release"
        defines  { "RELEASE" }
        runtime  "Release"
        optimize "On"
