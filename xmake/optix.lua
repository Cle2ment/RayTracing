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
        local files = {source, "RayTracing/optix/Probe.h", "RayTracing/optix/LaunchParams.h",
                       "RayTracing/optix/Materials.h", "RayTracing/optix/Materials.cuh",
                       "RayTracing/optix/Environment.h", "RayTracing/optix/Environment.cuh",
                       "RayTracing/optix/Integrator.cuh", "RayTracing/optix/PixelIndex.h", "xmake/optix.lua", nvcc}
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
