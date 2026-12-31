-- The GUI and CLI ship a CPU asset compiler beside the executable.
target("peanut-assets")
set_kind("phony")
set_default(false)
on_build(function(target)
    os.vrunv("cargo", {
        "+stable",
        "build",
        "--locked",
        "--release",
        "--manifest-path",
        path.join(os.projectdir(), "tools/peanut-assets/Cargo.toml"),
    })
    os.cp("tools/peanut-assets/target/release/peanut-assets.exe", target:targetdir())
end)
on_run(function()
    local options = import("core.base.option")
    local args = {
        "+stable",
        "run",
        "--locked",
        "--release",
        "--quiet",
        "--manifest-path",
        path.join(os.projectdir(), "tools/peanut-assets/Cargo.toml"),
        "--",
    }
    table.join2(args, options.get("arguments") or {})
    os.execv("cargo", args)
end)
target_end()
