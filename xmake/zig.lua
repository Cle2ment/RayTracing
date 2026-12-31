-- Adding .zig to the C++ source set also selects Zig's executable linker.
-- Emit only an object, leaving the host CRT and link step to MSVC.
rule("rt.zig")
before_build(function(target)
    import("core.project.depend")
    import("lib.detect.find_tool")
    local zig = assert(find_tool("zig"), "Zig kernels require zig on PATH (tested with 0.17.1)")
    -- Package managers may keep the same launcher when switching compilers.
    local version = os.iorunv(zig.program, { "version" }):match("%S+")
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
    depend.on_changed(function()
        os.mkdir(path.directory(object))
        print("compiling.zig %s", source)
        os.vrunv(zig.program, args)
    end, {
        dependfile = target:dependfile(object),
        files = { source, "xmake/zig.lua", zig.program },
        values = table.join(args, { version }),
        changed = target:is_rebuilt() or not os.isfile(object),
    })
    table.insert(target:objectfiles(), object)
end)
rule_end()
