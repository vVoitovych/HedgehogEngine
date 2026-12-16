project "ufbx"
    kind "StaticLib"
    language "C"

    -- The library alone, one source and one header: its tests, examples and bindings are not built.
    files
    {
        "ufbx/ufbx.c",
        "ufbx/ufbx.h"
    }

    -- Third-party code, built as it ships (as yaml-cpp is): its own warnings are not ours to fix.
    warnings "Off"

    targetdir (IntermediatesDir)
    objdir    (IntermediatesDir)

    filter "system:windows"
       systemversion "latest"

    filter "configurations:Debug"
       defines { "DEBUG" }
       runtime "Debug"
       symbols "On"

    filter "configurations:Release"
       defines { "RELEASE" }
       runtime "Release"
       optimize "On"
