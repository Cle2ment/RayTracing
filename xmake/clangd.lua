-- Let Xmake compute flags and MSVC system paths. Only adapt the editor copy:
-- clangd needs a CUDA root, and shared sources should use the GUI target first.
rule("rt.clangd")
    set_kind("project")
    after_build(function ()
        import("core.base.json")
        import("core.base.task")
        import("core.project.config")
        import("core.project.depend")
        import("core.project.project")

        local output = path.join(os.projectdir(), "compile_commands.json")
        local staging = path.join(config.builddir(), ".gens", "clangd")
        local sources = {}
        for _, target in pairs(project.targets()) do
            table.join2(sources, (target:sourcefiles()))
        end
        table.sort(sources)
        depend.on_changed(function ()
            os.mkdir(staging)
            task.run("project", {kind = "compile_commands", lsp = "clangd", outputdir = staging})
            local entries = assert(json.loadfile(path.join(staging, "compile_commands.json")))
            local primary, headless = {}, {}
            for _, entry in ipairs(entries) do
                local args = entry.arguments
                if path.extension(entry.file) == ".cu" then
                    local sdk = path.directory(path.directory(args[1]))
                    table.insert(args, "--cuda-path=" .. sdk)
                end
                -- MSVC and nvcc spell the windowed target's define differently.
                if table.contains(args, "/DPN_PLATFORM_WINDOWS") or table.contains(args, "-DPN_PLATFORM_WINDOWS") then
                    table.insert(primary, entry)
                else
                    table.insert(headless, entry)
                end
            end
            assert(json.savefile(output, table.join(primary, headless)))
        end, {dependfile = path.join(staging, "commands.d"),
              changed = not os.isfile(output),
              files = table.join(project.allfiles(), config.filepath()),
              values = table.join(sources, {os.getenv("VULKAN_SDK") or ""})})
    end)
