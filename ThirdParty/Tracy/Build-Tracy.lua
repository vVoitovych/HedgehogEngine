project "Tracy"
    kind "StaticLib"
    language "C++"
    cppdialect "C++20"

    files { "tracy/public/TracyClient.cpp" }

    includedirs { "tracy/public" }

    targetdir (IntermediatesDir)
    objdir    (IntermediatesDir)

    filter "system:windows"
        systemversion "latest"

    filter "configurations:Debug"
        defines { "DEBUG" }
        runtime "Debug"
        symbols "On"

    filter "configurations:Release"
        -- Profiling is Release-only: measurements in Debug are misleading.
        -- TRACY_ON_DEMAND keeps overhead near zero until a Tracy server connects.
        -- TRACY_ONLY_LOCALHOST: the client (in the editor and in a shipped Release Game.exe alike)
        -- listens on 127.0.0.1 only, so no other machine can connect and read profiling data.
        -- A profiler on the same machine still connects. It is read in TracyClient.cpp's unity TU only
        -- (TracySocket.cpp: listen on 127.0.0.1, IPv4 only; TracyProfiler.cpp: announce on
        -- 127.255.255.255); no public header uses it, so other projects need not define it.
        defines { "RELEASE", "TRACY_ENABLE", "TRACY_ON_DEMAND", "TRACY_ONLY_LOCALHOST" }
        runtime "Release"
        optimize "On"
