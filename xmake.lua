-- Peanut Studio and the standalone sphere demo
set_project("PeanutStudio")
set_version("2.0")
set_xmakever("3.1.3")

set_defaultmode("release")
add_rules("mode.debug", "mode.release", "mode.releasedbg")
includes("xmake/zig.lua", "xmake/clangd.lua", "xmake/optix.lua")
add_rules("rt.clangd")

includes("xmake/options.lua", "xmake/toolchain.lua")
if peanut_build.cuda then
    set_config("cuda", peanut_build.cuda)
end
if peanut_build.peanut_ready then
    includes("Peanut/xmake/compositor.lua")
end

includes(
    "xmake/targets/framework.lua",
    "xmake/targets/ui.lua",
    "xmake/targets/assets.lua",
    "xmake/targets/rtx.lua",
    "xmake/targets/project.lua",
    "xmake/targets/studio.lua",
    "xmake/targets/spheres.lua"
)
