-- Peanut Studio and the standalone sphere demo
set_project("PeanutStudio")
set_version("2.0")
set_xmakever("3.1.3")

set_defaultmode("release")
add_rules("mode.debug", "mode.release", "mode.releasedbg")
includes("xmake/zig.lua", "xmake/clangd.lua", "xmake/optix.lua")
add_rules("rt.clangd")

option("rt_cuda")
set_default("detect")
set_values("detect", "on", "off")
set_showmenu(true)
set_description("CUDA renderer: detect the SDK, require it, or build CPU-only")
option_end()

option("rt_rgbe")
set_default("cpp")
set_values("cpp", "zig")
set_showmenu(true)
set_description("Studio HDR planar scanline decoder")
option_end()

option("rt_sphere_simd")
set_default("detect")
set_values("detect", "cpp", "zig")
set_showmenu(true)
set_description("Sphere CPU renderer: detect Zig, force parallel C++, or require Zig for AVX2/FMA")
option_end()

-- Use one SDK for both the host includes and Xmake's NVCC toolchain.
local function cuda_sdk()
    local function installed(root)
        return root
            and os.isfile(path.join(root, "bin", "nvcc.exe"))
            and os.isfile(path.join(root, "include", "cuda_runtime.h"))
            and os.isfile(path.join(root, "lib", "x64", "cudart.lib"))
    end
    local sdk = get_config("cuda") or os.getenv("CUDA_PATH")
    if installed(sdk) then
        return sdk
    end
    for _, dir in ipairs(path.splitenv(os.getenv("PATH") or "")) do
        if os.isfile(path.join(dir, "nvcc.exe")) and installed(path.directory(dir)) then
            return path.directory(dir)
        end
    end
end

local mode = get_config("rt_cuda") or "detect"
local cuda = mode ~= "off" and cuda_sdk()
if cuda then
    set_config("cuda", cuda)
end

local function optix_headers()
    local sdk = os.getenv("OptiX_ROOT") or os.getenv("OPTIX_PATH")
    local roots = sdk and { sdk }
        or os.dirs(path.join(os.getenv("ProgramData") or "C:/ProgramData", "NVIDIA Corporation", "OptiX SDK*"))
    for _, root in ipairs(roots) do
        if os.isfile(path.join(root, "include", "optix.h")) then
            return path.join(root, "include")
        end
    end
end
local optix = cuda and optix_headers()

local function add_environment()
    add_files("src/rtx/EnvironmentMap.cpp")
    if is_config("rt_rgbe", "zig") then
        add_defines("PN_RGBE_ZIG")
        add_rules("rt.zig")
        set_values("rt.zig_source", "src/rtx/Rgbe.zig")
    end
end

local function sphere_simd()
    if is_config("rt_sphere_simd", "zig") then
        return true
    end
    if is_plat("windows") and is_arch("x64") and not is_config("rt_sphere_simd", "cpp") then
        for _, dir in ipairs(path.splitenv(os.getenv("PATH") or "")) do
            if os.isfile(path.join(dir, "zig.exe")) then
                return true
            end
        end
    end
    return false
end

local use_zig = sphere_simd()
local function add_sphere_simd()
    if use_zig then
        add_defines("PN_SPHERE_ZIG")
        add_rules("rt.zig")
        set_values("rt.zig_source", "examples/spheres/src/PathTracer.zig")
        set_values("rt.zig_cpu", "baseline+avx2+fma")
    end
end

-- ── External packages ──
add_requires("glm 1.0.3")
add_requires("stb 2026.03.18")
add_requires("glfw 3.4")
add_requires("catch2 3.11.0", { system = false })

local vulkan_sdk = os.getenv("VULKAN_SDK") or ""
local peanut_ready = os.isfile("Peanut/Peanut/src/Peanut/Application.cpp")
    and os.isfile("Peanut/vendor/imgui/imgui.cpp")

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
    add_files("Peanut/Peanut/src/**.cpp")
    add_files(
        "Peanut/vendor/imgui/imgui.cpp",
        "Peanut/vendor/imgui/imgui_draw.cpp",
        "Peanut/vendor/imgui/imgui_tables.cpp",
        "Peanut/vendor/imgui/imgui_widgets.cpp",
        "Peanut/vendor/imgui/imgui_demo.cpp",
        "Peanut/vendor/imgui/backends/imgui_impl_vulkan.cpp",
        "Peanut/vendor/imgui/backends/imgui_impl_glfw.cpp",
        { public = false }
    )
end

-- Include paths
add_includedirs(
    "Peanut/Peanut/src",
    "Peanut/vendor/imgui",
    "Peanut/vendor/imgui/backends",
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

-- The viewport and the readback regression must use identical device code.
local function add_cuda_session()
    add_defines("PN_CUDA")
    add_includedirs("src")
    add_files("examples/spheres/src/CUDASession.cpp", { languages = "c++23" })
    add_files("examples/spheres/src/CUDARenderer.cu", { languages = "c++20" })
    add_links("cudart")
    for _, arch in ipairs({ "75", "86", "89", "120" }) do
        add_cugencodes("compute_" .. arch, "sm_" .. arch)
    end
    add_cuflags("--use_fast_math")
    if is_mode("release") then
        add_cuflags("-lineinfo")
    end
end

-- ── Sphere demo ──
target("peanut-spheres")
set_kind("binary")
set_default(false)
if mode == "on" and not cuda then
    on_load(function()
        raise("CUDA required: set CUDA_PATH or pass --cuda=<Toolkit directory> with nvcc, headers and x64 libraries")
    end)
end

-- Source files
add_files("examples/spheres/src/*.cpp|CUDABackend.cpp|CUDASession.cpp", { languages = "c++23" })
if peanut_ready then
    add_files("Peanut/Peanut/EntryPoint.cpp", { languages = "c++23" })
end

-- Depend on Peanut
add_deps("Peanut")
add_packages("glfw")

-- Inherit Peanut's include paths
add_packages("glm")
add_packages("stb")
add_includedirs(
    "Peanut/vendor/imgui",
    "Peanut/vendor/imgui/backends",
    "Peanut/Peanut/src",
    path.join(vulkan_sdk, "Include")
)

-- Warnings for MSVC: /W4 = equivalent to -Wall -Wextra
-- Suppress: C4100 (unused param, common in vendor callbacks), C4062 (unhandled enum, noise)
if is_plat("windows") then
    add_cxflags("/utf-8", "/EHsc", "/W4", "/wd4100", "/wd4062")
    add_defines("PN_PLATFORM_WINDOWS", "NOMINMAX")
    add_links("opengl32", "gdi32")
end

-- Config defines
add_defines(is_mode("debug") and "PN_DEBUG" or "PN_RELEASE")

add_sphere_simd()
if cuda then
    add_cuda_session()
    add_files("examples/spheres/src/CUDABackend.cpp", "src/gpu/VkCUDAInterop.cpp", { languages = "c++23" })
    if optix then
        add_defines("PN_OPTIX")
        add_files("src/gpu/OptiXDenoiser.cpp", { languages = "c++23" })
        add_includedirs(optix)
        add_links("cuda", "Advapi32")
    end
end

-- Strict CUDA regression: no windowing, OptiX, or CPU fallback.
if cuda then
    target("peanut-spheres-readback")
    set_kind("binary")
    set_default(false)
    add_packages("glm")
    add_includedirs("examples/spheres/src")
    add_files(
        "examples/spheres/src/BVH.cpp",
        "examples/spheres/src/Camera.cpp",
        "examples/spheres/tools/CUDAReadback.cpp",
        { languages = "c++23" }
    )
    if is_plat("windows") then
        add_cxflags("/utf-8", "/EHsc", "/W4")
        add_defines("NOMINMAX")
    end
    add_defines(is_mode("debug") and "PN_DEBUG" or "PN_RELEASE")
    add_cuda_session()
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
    add_files("src/rtx/TraceSession.cpp")
    add_files("src/rtx/ScenePacket.cpp", "src/rtx/SceneTrace.cpp")
    add_environment()
    add_files("src/rtx/TriangleLights.cpp")
    add_files("src/rtx/Offline.cpp", "src/project/ProjectScene.cpp")
    add_files("src/rtx/ImageOutput.cpp")
    add_packages("glm", "stb")
    add_includedirs("src/rtx", optix, path.join(cuda, "include"))
    add_linkdirs(path.join(cuda, "lib", "x64"), { public = true })
    add_links("cuda", "Advapi32", { public = true })
    add_cxflags("/utf-8", "/EHsc", "/W4")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
    target_end()
end

-- File-backed projects are shared by the GUI, CLI and CPU checks. No GPU or window system.
target("peanut-project")
set_default(false)
set_kind("static")
set_languages("c++23")
add_files(
    "src/project/Workspace.cpp",
    "src/project/Project.cpp",
    "src/project/ProjectFiles.cpp",
    "src/project/Import.cpp"
)
add_cxflags("/utf-8", "/EHsc", "/W4")
add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
add_links("bcrypt", { public = true })
target_end()

-- No GUI packages, Vulkan device, CPU renderer or denoiser in this target.
target("peanut-cli")
set_default(false)
if cuda and optix then
    set_kind("binary")
    set_basename("peanut")
    set_languages("c++23")
    add_deps("peanut-rtx", "peanut-project", "peanut-assets")
    add_files("src/cli/PeanutCLI.cpp", "src/cli/Diagnostics.cpp", "src/cli/Exr.cpp")
    add_packages("glm", "stb")
    add_cxflags("/utf-8", "/EHsc", "/W4")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
else
    set_kind("phony")
    on_build(function()
        raise("peanut-cli requires CUDA and OptiX SDK 9.1: enable --rt_cuda=on and set OptiX_ROOT")
    end)
end
target_end()

-- The GUI and CLI ship a CPU asset compiler beside the executable.
target("peanut-assets")
set_kind("phony")
set_default(false)
on_build(function(target)
    os.vrunv("cargo", {
        "+stable",
        "build",
        "--locked",
        "--release",
        "--manifest-path",
        path.join(os.projectdir(), "tools/peanut-assets/Cargo.toml"),
    })
    os.cp("tools/peanut-assets/target/release/peanut-assets.exe", target:targetdir())
end)
on_run(function()
    local options = import("core.base.option")
    local args = {
        "+stable",
        "run",
        "--locked",
        "--release",
        "--quiet",
        "--manifest-path",
        path.join(os.projectdir(), "tools/peanut-assets/Cargo.toml"),
        "--",
    }
    table.join2(args, options.get("arguments") or {})
    os.execv("cargo", args)
end)
target_end()

-- Pure editing semantics are testable without a GPU or desktop session.
target("peanut-workspace-check")
set_default(false)
set_kind("binary")
set_languages("c++23")
add_files("src/project/Workspace.cpp", "test/studio/WorkspaceTests.cpp")
if is_plat("windows") then
    add_cxflags("/utf-8", "/EHsc", "/W4")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
end
target_end()

target("peanut-environment-check")
set_default(false)
set_kind("binary")
set_languages("c++23")
add_environment()
add_files("verification/environment.cpp")
add_cxflags("/utf-8", "/EHsc", "/W4")
add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
target_end()

-- CPU loading, validation and environment sampling tables, without a GPU session.
target("peanut-load-benchmark")
set_default(false)
set_kind("binary")
set_languages("c++23")
add_environment()
add_files("src/rtx/ScenePacket.cpp", "test/studio/LoadBenchmark.cpp")
add_includedirs("src/rtx")
add_cxflags("/utf-8", "/EHsc", "/W4")
add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
target_end()

target("peanut-project-check")
set_default(false)
set_kind("binary")
set_languages("c++23")
add_deps("peanut-project", "peanut-assets")
add_environment()
add_files("test/studio/ProjectTests.cpp", "src/rtx/ScenePacket.cpp")
add_cxflags("/utf-8", "/EHsc", "/W4")
add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
target_end()

-- Studio is the only default entry point; the sphere demo remains explicit.
for _, program in ipairs({ "peanut-editor", "peanut-editor-check", "peanut-display-check" }) do
    target(program)
    set_default(program == "peanut-editor")
    if cuda and optix and peanut_ready then
        set_kind("binary")
        local host = { languages = "c++23" }
        add_deps("peanut-rtx", "peanut-project", "peanut-assets")
        add_files("src/editor/Preview.cpp", host)
        add_packages("glm")
        add_cxflags("/utf-8", "/EHsc", "/W4")
        add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
        if program ~= "peanut-editor-check" then
            add_deps("Peanut")
            add_files("src/editor/Editor.cpp", "src/editor/Panels.cpp", "src/editor/FileDialog.cpp", host)
            add_links("ole32", "uuid", "user32")
            if program == "peanut-editor" then
                add_files("src/editor/StudioMain.cpp", host)
            else
                add_files("test/studio/DisplayTests.cpp", "test/studio/DropTests.cpp", host)
            end
            add_files("src/editor/Display.cpp", "src/gpu/VkCUDAInterop.cpp", "src/gpu/OptiXDenoiser.cpp", host)
            add_files("src/editor/DisplayKernel.cu", { languages = "c++20" })
            for _, arch in ipairs({ "75", "86", "89", "120" }) do
                add_cugencodes("compute_" .. arch, "sm_" .. arch)
            end
            add_defines("PN_OPTIX", "PN_SHARED_OPTIX_TABLE")
            add_includedirs(optix, path.join(cuda, "include"))
            add_links("cudart")
            add_packages("glfw")
            add_includedirs("Peanut/Peanut/src", "Peanut/vendor/imgui", path.join(vulkan_sdk, "Include"))
            add_linkdirs(path.join(vulkan_sdk, "Lib"))
            add_links("vulkan-1", "Dwmapi", "opengl32", "gdi32", "shell32")
            add_defines("PN_PLATFORM_WINDOWS", "GLFW_INCLUDE_NONE")
        else
            add_files("test/studio/EditorTests.cpp", host)
        end
    else
        set_kind("phony")
        on_build(function()
            raise("Editor targets require Peanut with ImGui, CUDA and OptiX SDK 9.1")
        end)
    end
    target_end()
end

-- ── Sphere demo unit tests (Catch2 v3) ──
target("peanut-spheres-check")
set_kind("binary")
set_default(false)
set_languages("c++23")
add_packages("glm")
add_files("examples/spheres/src/Camera.cpp", "examples/spheres/src/BVH.cpp", "examples/spheres/src/CPUBackend.cpp")
add_sphere_simd()
add_files("examples/spheres/tests/*.cpp")
add_includedirs("examples/spheres/src")
add_packages("catch2", { components = { "main", "lib" } })

-- ── Sphere demo golden images (headless CPU renderer) ──
target("peanut-spheres-golden")
set_kind("binary")
set_default(false)
set_languages("c++23")

-- Core source files (CPU-only, no Peanut/GLFW/Vulkan dependencies)
add_files(
    "examples/spheres/src/CPUBackend.cpp",
    "examples/spheres/src/Camera.cpp",
    "examples/spheres/src/BVH.cpp",
    "examples/spheres/tools/GoldenRenderer.cpp"
)

add_packages("glm", "stb")
add_includedirs("examples/spheres/src")

if is_plat("windows") then
    add_cxflags("/utf-8", "/EHsc", "/W4", "/wd4100", "/wd4062")
    add_defines("NOMINMAX")
end

add_sphere_simd()
