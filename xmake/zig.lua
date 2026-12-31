-- Adding .zig to the C++ source set also selects Zig's executable linker.
-- Emit only an object, leaving the host CRT and link step to MSVC.
rule("rt.zig")
before_build(function(target)
    import("core.project.depend")
    import("lib.detect.find_tool")
    local zig = assert(find_tool("zig"), "Zig kernels require zig on PATH (tested with 0.17.1)")
    -- A package-manager launcher can be older than the Zig binary it runs.
    -- Both the JSON and ZON forms of `zig env` report the actual executable.
    local env = os.iorunv(zig.program, { "env" })
    local function env_field(name)
        return env:match('[."]' .. name .. '"?%s*[:=]%s*"([^"]+)"')
    end
    local compiler = env_field("zig_exe")
    local files = { "xmake/zig.lua", zig.program }
    if compiler then
        compiler = compiler:gsub("\\\\", "\\")
        if compiler ~= zig.program then
            table.insert(files, compiler)
        end
    end
    local source = target:values("rt.zig_source")
    local object = target:objectfile(source)
    local args = {
        "build-obj",
        source,
        "-target",
        "x86_64-windows-msvc",
        "-mcpu=" .. (target:values("rt.zig_cpu") or "baseline"),
        "-O",
        "ReleaseFast",
        "-femit-bin=" .. object,
        "--cache-dir",
        path.join(target:objectdir(), "zig-cache"),
    }
    table.insert(files, source)
    local dependfile = target:dependfile(object)
    depend.on_changed(function()
        os.mkdir(path.directory(object))
        os.tryrm(dependfile)
        print("compiling.zig %s", source)
        os.vrunv(zig.program, args)
    end, {
        dependfile = dependfile,
        files = files,
        values = table.join(args, {
            env_field("version") or os.iorunv(zig.program, { "version" }),
            env_field("lib_dir") or "",
        }),
        changed = target:is_rebuilt() or not os.isfile(object),
    })
    table.insert(target:objectfiles(), object)
end)
rule_end()
