-- Cargo owns the archive and its generated CXX headers. A native static
-- dependency makes Xmake track the archive timestamp when linking consumers.
target("peanut-ui")
set_kind("static")
set_default(false)
set_basename("peanut_ui")
set_policy("build.fence", true)
-- Rust's native-static-libs, excluding the CRT selected by MSVC.
add_syslinks("kernel32", "ntdll", "userenv", "ws2_32", "dbghelp", "synchronization", { interface = true })
-- CPUI/winit imports otherwise resolved by the windows-targets import library.
add_syslinks("advapi32", "comdlg32", "dwmapi", "imm32", "user32", "uxtheme", { interface = true })

on_load(function(target)
    local config = import("core.project.config")
    local runtime = config.get("runtimes") or config.get("vs_runtime")
    if not runtime then
        runtime = (target:policy("build.c++.msvc.runtime") or "MT") .. (is_mode("debug") and "d" or "")
    end
    local cargo_dir = path.absolute(path.join(config.builddir(), "cargo", "peanut-ui", runtime), os.projectdir())
    target:data_set("peanut.ui.cargo_dir", cargo_dir)
    target:data_set("peanut.ui.runtime", runtime)
    target:set("targetdir", path.join(cargo_dir, "x86_64-pc-windows-msvc", "release"))
    target:add("includedirs", path.join(cargo_dir, "cxxbridge"), { interface = true })
    -- NVCC also emits a host object during device linking. Match the CRT of
    -- the application and the CXX bridge instead of mixing LIBCMT with MSVCRT.
    target:add("culdflags", "-Xcompiler=/" .. runtime, { interface = true, force = true })
    -- This target has no Xmake-compiled sources to export a linker input.
    target:add("links", target:targetfile(), { interface = true })
end)

on_build(function(target)
    assert(target:is_plat("windows") and target:arch() == "x64", "peanut-ui requires Windows x64 MSVC")
    local runtime = target:data("peanut.ui.runtime")
    assert(
        runtime == "MT" or runtime == "MTd" or runtime == "MD" or runtime == "MDd",
        "peanut-ui requires the MSVC runtime MT, MTd, MD or MDd"
    )
    local cargo_dir = target:data("peanut.ui.cargo_dir")
    local separator = string.char(31)
    local rustflags = os.getenv("CARGO_ENCODED_RUSTFLAGS")
    if not rustflags then
        rustflags = table.concat((os.getenv("RUSTFLAGS") or ""):split(" ", { plain = true }), separator)
    end
    local crt = (runtime:sub(1, 2) == "MT" and "+" or "-") .. "crt-static"
    if rustflags ~= "" then
        rustflags = rustflags .. separator
    end
    local envs = {
        CARGO_TARGET_DIR = cargo_dir,
        CARGO_ENCODED_RUSTFLAGS = rustflags .. "-C" .. separator .. "target-feature=" .. crt,
    }
    -- cc-rs defaults to /MD or /MT even for the debug CRT. Supply its MSVC
    -- release-profile flags once, with the same runtime as the Xmake host.
    if runtime:sub(-1) == "d" then
        envs.CRATE_CC_NO_DEFAULTS = "1"
        for _, key in ipairs({ "CFLAGS_x86_64-pc-windows-msvc", "CXXFLAGS_x86_64-pc-windows-msvc" }) do
            envs[key] = "/nologo /O2 /Brepro /" .. runtime .. " " .. (os.getenv(key) or "")
        end
    end
    os.vrunv("cargo", {
        "+stable",
        "build",
        "--locked",
        "--release",
        "--target",
        "x86_64-pc-windows-msvc",
        "--target-dir",
        cargo_dir,
        "--manifest-path",
        path.join(os.projectdir(), "src/ui/Cargo.toml"),
    }, { envs = envs })
end)
target_end()
