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

    -- NDEBUG turns ufbx's asserts off: a file it cannot read is an error to log, never an abort.
    filter "configurations:Release"
       defines { "RELEASE", "NDEBUG" }
       runtime "Release"
       optimize "On"
