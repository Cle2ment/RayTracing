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
        local device_entries = {}
        local launch_params = "RayTracing/optix/LaunchParams.h"
        local cuda_headers = os.files("RayTracing/src/*.cuh")
        table.join2(sources, cuda_headers)
        for _, target in pairs(project.targets()) do
            table.join2(sources, (target:sourcefiles()))
            -- Standalone PTX programs do not appear in Xmake's host compilation database.
            local source = target:values("rt.ptx_source")
            if source then
                local cuda, optix = target:values("rt.cuda"), target:values("rt.optix")
                local programs = table.join({source}, os.files(path.join(path.directory(source), "*.cuh")))
                table.join2(sources, programs, {cuda, optix, launch_params})
                for _, file in ipairs(programs) do
                    table.insert(device_entries, {
                        directory = os.projectdir(), file = file,
                        arguments = {"clang++", "-std=c++17", "--cuda-path=" .. cuda, "-I" .. optix, "-xcuda", "-c", file}
                    })
                end
            end
        end
        table.sort(sources)
        depend.on_changed(function ()
            os.mkdir(staging)
            task.run("project", {kind = "compile_commands", lsp = "clangd", outputdir = staging})
            local entries = assert(json.loadfile(path.join(staging, "compile_commands.json")))
            local primary, headless = {}, {}
            local launch_params_entries = {}
            local cuda_sdk
            for _, entry in ipairs(entries) do
                local args = entry.arguments
                if path.extension(entry.file) == ".cu" then
                    cuda_sdk = path.directory(path.directory(args[1]))
                    table.insert(args, "--cuda-path=" .. cuda_sdk)
                end
                -- MSVC and nvcc spell the windowed target's define differently.
                if table.contains(args, "/DPN_PLATFORM_WINDOWS") or table.contains(args, "-DPN_PLATFORM_WINDOWS") then
                    table.insert(primary, entry)
                else
                    table.insert(headless, entry)
                end
                -- Use the RTX host flags for this shared header, not a CPU-only inference.
                if ("/" .. entry.file:gsub("\\", "/")):match("/RayTracing/optix/TraceSession%.cpp$") then
                    local header_args = {}
                    for i, arg in ipairs(args) do
                        header_args[i] = arg == entry.file and launch_params or arg
                    end
                    table.insert(header_args, "/TP")
                    table.insert(launch_params_entries, {
                        directory = entry.directory, file = launch_params, arguments = header_args
                    })
                end
            end
            -- Otherwise clangd can infer MSVC flags from a similarly named .cpp.
            if cuda_sdk then
                for _, header in ipairs(cuda_headers) do
                    table.insert(device_entries, {
                        directory = os.projectdir(), file = header,
                        arguments = {"clang++", "--cuda-path=" .. cuda_sdk, "-xcuda", "-c", header}
                    })
                end
            end
            assert(json.savefile(output, table.join(primary, headless, device_entries, launch_params_entries)))
        end, {dependfile = path.join(staging, "commands.d"),
              changed = not os.isfile(output),
              files = table.join(project.allfiles(), config.filepath()),
              values = table.join(sources, {os.getenv("VULKAN_SDK") or ""})})
    end)
