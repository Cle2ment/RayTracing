-- OptiX loads PTX at runtime. Do not link the device programs into the CUDA
-- executable or add them to the legacy RayTracing/src glob.
rule("rt.optix_ptx")
    before_build(function (target)
        import("core.project.depend")
        local nvcc = path.join(target:values("rt.cuda"), "bin", "nvcc.exe")
        local include = target:values("rt.optix")
        local source = target:values("rt.ptx_source")
        local output = path.join(target:targetdir(), "Probe.ptx")
        local args = {"--ptx", "--std=c++17", "--gpu-architecture=compute_75",
                      "-I" .. include, source, "-o", output}
        -- Track device code and its shared layouts, including newly added integrator headers.
        local files = {source, "xmake/optix.lua", nvcc}
        for _, pattern in ipairs({"*.h", "*.cuh"}) do
            table.join2(files, os.files(path.join(path.directory(source), pattern)))
        end
        table.join2(files, os.files(path.join(include, "**.h")))
        table.sort(files)
        depend.on_changed(function ()
            os.mkdir(target:targetdir())
            print("compiling.optix %s", source)
            local msvc = target:toolchain("msvc")
            os.vrunv(nvcc, args, {envs = msvc and msvc:runenvs()})
        end, {dependfile = target:dependfile(output), files = files, values = args,
              changed = target:is_rebuilt() or not os.isfile(output)})
    end)
rule_end()
