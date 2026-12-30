-- The vendored compiler need not be on PATH. Keep each target/mode independent.
rule("rt.ispc")
set_extensions(".ispc")
on_config(function(target)
    target:add("includedirs", target:autogendir())
end)
before_buildcmd_file(function(target, batchcmds, source, opt)
    local compiler = path.join(os.projectdir(), "vendor", "ispc", "bin", "ispc.exe")
    assert(os.isfile(compiler), "ISPC compiler missing; run scripts/Install-ISPC.ps1 before configuring")
    local object = target:objectfile(source)
    local header = path.join(target:autogendir(), "ispc", path.basename(source) .. "_ispc.h")
    batchcmds:show_progress(opt.progress, "compiling.ispc %s", source)
    batchcmds:mkdir(path.directory(object))
    batchcmds:mkdir(path.directory(header))
    batchcmds:vrunv(compiler, {
        "--target=avx2",
        "--arch=x86-64",
        "--opt=disable-assertions",
        path(source),
        "-o",
        path(object),
        "-h",
        path(header),
    })
    table.insert(target:objectfiles(), object)
    -- The header is an output, often newer than the object by a millisecond.
    batchcmds:add_depfiles(source, compiler, "xmake/ispc.lua")
    batchcmds:set_depmtime(os.isfile(header) and os.mtime(object) or 0)
    batchcmds:set_depcache(target:dependfile(object))
end)
