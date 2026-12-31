-- Xmake resolves source and include paths relative to this file.
local mode = peanut_build.cuda_mode
local cuda = peanut_build.cuda
local optix = peanut_build.optix
local vulkan_sdk = peanut_build.vulkan_sdk
local peanut_ready = peanut_build.peanut_ready

local function add_sphere_simd()
    if peanut_build.sphere_simd then
        add_defines("PN_SPHERE_ZIG")
        add_rules("rt.zig")
        set_values("rt.zig_source", "examples/spheres/src/PathTracer.zig")
        set_values("rt.zig_cpu", "baseline+avx2+fma")
    end
end

-- The viewport and the readback regression must use identical device code.
local function add_cuda_session()
    add_defines("PN_CUDA")
    add_includedirs("../../src")
    add_files("../../examples/spheres/src/CUDASession.cpp", { languages = "c++23" })
    add_files("../../examples/spheres/src/CUDARenderer.cu", { languages = "c++20" })
    add_links("cudart")
    peanut_build.add_cuda_archs()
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
add_files("../../examples/spheres/src/*.cpp|CUDABackend.cpp|CUDASession.cpp", { languages = "c++23" })
if peanut_ready then
    add_files("../../Peanut/Peanut/EntryPoint.cpp", { languages = "c++23" })
end

-- Depend on Peanut
add_deps("Peanut")
add_packages("glfw")

-- Inherit Peanut's include paths
add_packages("glm")
add_packages("stb")
add_includedirs(
    "../../Peanut/vendor/imgui",
    "../../Peanut/vendor/imgui/backends",
    "../../Peanut/Peanut/src",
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
    add_files("../../examples/spheres/src/CUDABackend.cpp", "../../src/gpu/VkCUDAInterop.cpp", { languages = "c++23" })
    if optix then
        add_defines("PN_OPTIX")
        add_files("../../src/gpu/OptiXDenoiser.cpp", { languages = "c++23" })
        add_includedirs(optix)
        add_links("cuda", "Advapi32")
    end
end

target_end()

-- Strict CUDA regression: no windowing, OptiX, or CPU fallback.
if cuda then
    target("peanut-spheres-readback")
    set_kind("binary")
    set_default(false)
    add_packages("glm")
    add_includedirs("../../examples/spheres/src")
    add_files(
        "../../examples/spheres/src/BVH.cpp",
        "../../examples/spheres/src/Camera.cpp",
        "../../examples/spheres/tools/CUDAReadback.cpp",
        { languages = "c++23" }
    )
    if is_plat("windows") then
        add_cxflags("/utf-8", "/EHsc", "/W4")
        add_defines("NOMINMAX")
    end
    add_defines(is_mode("debug") and "PN_DEBUG" or "PN_RELEASE")
    add_cuda_session()
    target_end()
end

-- ── Sphere demo unit tests (Catch2 v3) ──
target("peanut-spheres-check")
set_kind("binary")
set_default(false)
set_languages("c++23")
add_packages("glm")
add_files(
    "../../examples/spheres/src/Camera.cpp",
    "../../examples/spheres/src/BVH.cpp",
    "../../examples/spheres/src/CPUBackend.cpp"
)
add_sphere_simd()
add_files("../../examples/spheres/tests/*.cpp")
add_includedirs("../../examples/spheres/src")
add_packages("catch2", { components = { "main", "lib" } })

target_end()

-- ── Sphere demo golden images (headless CPU renderer) ──
target("peanut-spheres-golden")
set_kind("binary")
set_default(false)
set_languages("c++23")

-- Core source files (CPU-only, no Peanut/GLFW/Vulkan dependencies)
add_files(
    "../../examples/spheres/src/CPUBackend.cpp",
    "../../examples/spheres/src/Camera.cpp",
    "../../examples/spheres/src/BVH.cpp",
    "../../examples/spheres/tools/GoldenRenderer.cpp"
)

add_packages("glm", "stb")
add_includedirs("../../examples/spheres/src")

if is_plat("windows") then
    add_cxflags("/utf-8", "/EHsc", "/W4", "/wd4100", "/wd4062")
    add_defines("NOMINMAX")
end

add_sphere_simd()
target_end()
