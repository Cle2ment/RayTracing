-- Xmake resolves source and include paths relative to this file.
local cuda = peanut_build.cuda
local optix = peanut_build.optix

function peanut_build.add_environment()
    add_files("../../src/rtx/EnvironmentMap.cpp")
    if is_config("rt_rgbe", "zig") then
        add_defines("PN_RGBE_ZIG")
        add_rules("rt.zig")
        set_values("rt.zig_source", "src/rtx/Rgbe.zig")
    elseif is_config("rt_rgbe", "asm") then
        if not (is_plat("windows") and is_arch("x64")) then
            on_load(function()
                raise("The RGBE assembly kernel requires Windows x64")
            end)
        end
        add_defines("PN_RGBE_ASM")
        add_files("../../src/rtx/Rgbe.asm")
    end
end

-- One PTX output and one host implementation for CLI and editor.
if cuda and optix then
    target("peanut-rtx")
    set_kind("static")
    set_default(false)
    set_languages("c++23")
    add_rules("rt.optix_ptx")
    set_values("rt.ptx_source", "src/rtx/Probe.cu")
    set_values("rt.cuda", cuda)
    set_values("rt.optix", optix)
    add_files("../../src/rtx/TraceSession.cpp")
    add_files("../../src/rtx/ScenePacket.cpp", "../../src/rtx/SceneTrace.cpp")
    peanut_build.add_environment()
    add_files("../../src/rtx/TriangleLights.cpp")
    add_files("../../src/rtx/Offline.cpp", "../../src/project/ProjectScene.cpp")
    add_files("../../src/rtx/ImageOutput.cpp")
    add_packages("glm", "stb")
    add_includedirs("../../src/rtx", optix, path.join(cuda, "include"))
    add_linkdirs(path.join(cuda, "lib", "x64"), { public = true })
    add_links("cuda", "Advapi32", { public = true })
    add_cxflags("/utf-8", "/EHsc", "/W4")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
    target_end()
end

target("peanut-environment-check")
set_default(false)
set_kind("binary")
set_languages("c++23")
peanut_build.add_environment()
add_files("../../verification/environment.cpp")
add_cxflags("/utf-8", "/EHsc", "/W4")
add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
target_end()

-- CPU loading, validation and environment sampling tables, without a GPU session.
target("peanut-load-benchmark")
set_default(false)
set_kind("binary")
set_languages("c++23")
peanut_build.add_environment()
add_files("../../src/rtx/ScenePacket.cpp", "../../test/studio/LoadBenchmark.cpp")
add_includedirs("../../src/rtx")
add_cxflags("/utf-8", "/EHsc", "/W4")
add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
target_end()
