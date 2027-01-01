-- Xmake resolves source and include paths relative to this file.
local vulkan_sdk = peanut_build.vulkan_sdk
local peanut_ready = peanut_build.peanut_ready

-- ── Peanut (static library) ──
target("Peanut")
set_kind("static")
set_default(false)
set_languages("c++17")
before_build(function()
    assert(peanut_ready, "Initialize Peanut with git submodule update --init -- Peanut")
    local sdk = os.getenv("VULKAN_SDK")
    assert(
        sdk
            and os.isfile(path.join(sdk, "Include", "vulkan", "vulkan.h"))
            and os.isfile(path.join(sdk, "Lib", "vulkan-1.lib")),
        "Set VULKAN_SDK to the Vulkan SDK root to build the interactive renderer"
    )
end)
add_packages("glm", "stb", "glfw")

-- Headless CI checks out only the main repository.
if peanut_ready then
    add_rules("peanut.compositor")
    add_files("../../Peanut/Peanut/src/**.cpp")
end

-- Include paths
add_includedirs("../../Peanut/Peanut/src", path.join(vulkan_sdk, "Include"))

-- Vulkan link
add_links("vulkan-1")
add_linkdirs(path.join(vulkan_sdk, "Lib"))

-- Windows
if is_plat("windows") then
    add_defines("PN_PLATFORM_WINDOWS", "GLFW_INCLUDE_NONE", "_CRT_SECURE_NO_WARNINGS")
    add_links("gdi32", "user32", "kernel32", "shell32")
end

-- Config defines
add_defines(is_mode("debug") and "PN_DEBUG" or "PN_RELEASE")
target_end()
