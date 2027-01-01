-- OptiX loads PTX at runtime. Do not link the device programs into the CUDA
-- executable or add them to the sphere demo source glob.
rule("rt.optix_ptx")
before_build(function(target)
    import("core.project.depend")
    local nvcc = path.join(target:values("rt.cuda"), "bin", "nvcc.exe")
    local include = target:values("rt.optix")
    local source = target:values("rt.ptx_source")
    local output = path.join(target:targetdir(), "Probe.ptx")
    local dependfile = target:dependfile(output)
    local depfile = dependfile .. ".nvcc"
    local args = {
        "--ptx",
        "--std=c++17",
        "--gpu-architecture=compute_75",
        "-I" .. include,
        "-MD",
        "-MF",
        depfile,
        "-MT",
        "Probe.ptx",
        source,
        "-o",
        output,
    }
    local define = target:values("rt.ptx_define")
    if define then
        table.insert(args, define)
    end
    local msvc = target:toolchain("msvc")
    local envs = msvc and msvc:runenvs()
    local host_compiler = msvc and msvc:tool("cc")
    local values = table.join(args, {
        nvcc,
        host_compiler or "",
        os.getenv("NVCC_PREPEND_FLAGS") or "",
        os.getenv("NVCC_APPEND_FLAGS") or "",
    })

    -- NVCC records the actual transitive headers, including those in the SDK.
    -- Unlike depend.on_changed's fixed file list, it may change after each compile.
    if
        not target:is_rebuilt()
        and os.isfile(output)
        and not depend.is_changed(depend.load(dependfile) or {}, { lastmtime = os.mtime(dependfile), values = values })
    then
        return
    end

    os.mkdir(target:targetdir())
    os.mkdir(path.directory(dependfile))
    -- Do not accept stale dependency data after an interrupted or failed build.
    os.tryrm(dependfile)
    os.tryrm(depfile)
    print("compiling.optix %s", source)
    os.vrunv(nvcc, args, { envs = envs })
    local depfiles = io.readfile(depfile, { continuation = "\\" })
    -- NVCC emits "Probe.ptx :", but Xmake's GCC parser expects "Probe.ptx:".
    assert(depfiles and depfiles:match("^Probe%.ptx%s*:%s*%S"), "NVCC did not write dependencies for " .. source)
    depfiles = depfiles:gsub("^Probe%.ptx%s*:", "Probe.ptx:", 1)
    local files = { source, "xmake/optix.lua", nvcc }
    if host_compiler then
        table.insert(files, host_compiler)
    end
    depend.save({ files = files, values = values, depfiles = depfiles, depfiles_format = "gcc" }, dependfile)
    os.tryrm(depfile)
end)
rule_end()
