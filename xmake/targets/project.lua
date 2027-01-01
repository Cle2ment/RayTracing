-- Xmake resolves source and include paths relative to this file.
-- File-backed projects are shared by the GUI, CLI and CPU checks. No GPU or window system.
target("peanut-project")
set_default(false)
set_kind("static")
set_languages("c++23")
add_deps("peanut-scene")
add_files(
    "../../src/project/ProjectScene.cpp",
    "../../src/project/Workspace.cpp",
    "../../src/project/Project.cpp",
    "../../src/project/ProjectCodec.cpp",
    "../../src/project/ProjectFiles.cpp",
    "../../src/project/Import.cpp"
)
add_cxflags("/utf-8", "/EHsc", "/W4")
add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
add_links("bcrypt", { public = true })
target_end()

-- Pure editing semantics are testable without a GPU or desktop session.
target("peanut-workspace-check")
set_default(false)
set_kind("binary")
set_languages("c++23")
add_files("../../src/project/Workspace.cpp", "../../src/editor/EditorEdits.cpp", "../../test/studio/WorkspaceTests.cpp")
if is_plat("windows") then
    add_cxflags("/utf-8", "/EHsc", "/W4")
    add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
end
target_end()

target("peanut-project-check")
set_default(false)
set_kind("binary")
set_languages("c++23")
add_deps("peanut-project", "peanut-assets")
add_packages("glm")
add_files("../../test/studio/ProjectTests.cpp")
add_cxflags("/utf-8", "/EHsc", "/W4")
add_defines("NOMINMAX", "WIN32_LEAN_AND_MEAN")
target_end()
