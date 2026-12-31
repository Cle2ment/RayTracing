-- Xmake resolves source and include paths relative to this file.
local vulkan_sdk = peanut_build.vulkan_sdk
local peanut_ready = peanut_build.peanut_ready

-- ── Peanut (static library) ──
target("Peanut")
set_kind("static")
set_default(false)
set_languages("c++17")
before_build(function()
    assert(peanut_ready, "Initialize Peanut and ImGui with git submodule update --init --recursive")
    local sdk = os.getenv("VULKAN_SDK")
    assert(
        sdk
            and os.isfile(path.join(sdk, "Include", "vulkan", "vulkan.h"))
            and os.isfile(path.join(sdk, "Lib", "vulkan-1.lib")),
        "Set VULKAN_SDK to the Vulkan SDK root to build the interactive renderer"
    )
end)
add_packages("glm", "stb", "glfw")

-- Headless CI checks out only the main repository, without GUI submodules.
if peanut_ready then
    add_files("../../Peanut/Peanut/src/**.cpp")
    add_files(
        "../../Peanut/vendor/imgui/imgui.cpp",
        "../../Peanut/vendor/imgui/imgui_draw.cpp",
        "../../Peanut/vendor/imgui/imgui_tables.cpp",
        "../../Peanut/vendor/imgui/imgui_widgets.cpp",
        "../../Peanut/vendor/imgui/imgui_demo.cpp",
        "../../Peanut/vendor/imgui/backends/imgui_impl_vulkan.cpp",
        "../../Peanut/vendor/imgui/backends/imgui_impl_glfw.cpp",
        { public = false }
    )
end

-- Include paths
add_includedirs(
    "../../Peanut/Peanut/src",
    "../../Peanut/vendor/imgui",
    "../../Peanut/vendor/imgui/backends",
    path.join(vulkan_sdk, "Include")
)

-- Vulkan link
add_links("vulkan-1")
add_linkdirs(path.join(vulkan_sdk, "Lib"))

-- Windows
if is_plat("windows") then
    add_defines("PN_PLATFORM_WINDOWS", "_CRT_SECURE_NO_WARNINGS")
    add_links("Dwmapi", "opengl32", "gdi32", "user32", "kernel32", "shell32")
end

-- Config defines
add_defines(is_mode("debug") and "PN_DEBUG" or "PN_RELEASE")
target_end()
