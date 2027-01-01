-- Xmake resolves source and include paths relative to this file.
local cuda = peanut_build.cuda
local optix = peanut_build.optix
local vulkan_sdk = peanut_build.vulkan_sdk
local peanut_ready = peanut_build.peanut_ready

-- No GUI packages, Vulkan device, CPU renderer or denoiser in this target.
target("peanut-cli")
set_default(false)
if cuda and optix then
    set_kind("binary")
    set_basename("peanut")
    set_languages("c++23")
    add_deps("peanut-rtx", "peanut-project", "peanut-assets")
    add_files(
        "../../src/cli/PeanutCLI.cpp",
        "../../src/cli/Arguments.cpp",
        "../../src/cli/Diagnostics.cpp",
        "../../src/cli/Exr.cpp"
    )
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

-- CPU-only editor policy checks: no window, native GPU SDK, or asset compiler.
target("peanut-preview-check")
set_default(false)
set_kind("binary")
set_languages("c++23")
add_files("../../test/studio/PreviewScheduleTests.cpp")
add_cxflags("/utf-8", "/EHsc", "/W4")
target_end()

target("peanut-document-check")
set_default(false)
set_kind("binary")
set_languages("c++23")
add_files("../../src/editor/DocumentSession.cpp", "../../test/studio/DocumentSessionTests.cpp")
add_cxflags("/utf-8", "/EHsc", "/W4")
target_end()

-- Studio is the only default entry point; the sphere demo remains explicit.
for _, program in ipairs({ "peanut-editor", "peanut-editor-check", "peanut-display-check" }) do
    target(program)
    set_default(program == "peanut-editor")
    if cuda and optix and peanut_ready then
        set_kind("binary")
        local host = { languages = "c++23" }
        add_deps("peanut-rtx", "peanut-project", "peanut-assets")
        add_files("../../src/editor/Preview.cpp", host)
        add_packages("glm")
        add_cxflags("/utf-8", "/EHsc", "/W4")
        add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
        if program ~= "peanut-editor-check" then
            add_deps("Peanut")
            add_files(
                "../../src/editor/Editor.cpp",
                "../../src/editor/EditorController.cpp",
                "../../src/editor/EditorEdits.cpp",
                "../../src/editor/DocumentSession.cpp",
                "../../src/editor/Panels.cpp",
                "../../src/editor/PanelsInspector.cpp",
                "../../src/editor/PanelsOutliner.cpp",
                "../../src/editor/PanelsViewport.cpp",
                "../../src/editor/FileDialog.cpp",
                host
            )
            add_links("ole32", "uuid", "user32")
            if program == "peanut-editor" then
                add_files("../../src/editor/StudioMain.cpp", host)
            else
                add_files("../../test/studio/DisplayTests.cpp", "../../test/studio/DropTests.cpp", host)
            end
            add_files(
                "../../src/editor/Display.cpp",
                "../../src/gpu/VkCUDAInterop.cpp",
                "../../src/gpu/OptiXDenoiser.cpp",
                host
            )
            add_files("../../src/editor/DisplayKernel.cu", { languages = "c++20" })
            peanut_build.add_cuda_archs()
            add_defines("PN_OPTIX", "PN_SHARED_OPTIX_TABLE")
            add_includedirs(optix, path.join(cuda, "include"))
            add_links("cudart")
            add_packages("glfw")
            add_includedirs("../../Peanut/Peanut/src", "../../Peanut/vendor/imgui", path.join(vulkan_sdk, "Include"))
            add_linkdirs(path.join(vulkan_sdk, "Lib"))
            add_links("vulkan-1", "Dwmapi", "opengl32", "gdi32", "shell32")
            add_defines("PN_PLATFORM_WINDOWS", "GLFW_INCLUDE_NONE")
        else
            add_includedirs(path.join(cuda, "include"))
            add_files("../../test/studio/EditorTests.cpp", host)
        end
    else
        set_kind("phony")
        on_build(function()
            raise("Editor targets require Peanut with ImGui, CUDA and OptiX SDK 9.1")
        end)
    end
    target_end()
end
