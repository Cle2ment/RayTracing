-- SDK and compiler discovery runs in the included script's directory.
local project_root = os.projectdir()

-- Use one SDK for both the host includes and Xmake's NVCC toolchain.
local function cuda_sdk()
    local function installed(root)
        return root
            and os.isfile(path.join(root, "bin", "nvcc.exe"))
            and os.isfile(path.join(root, "include", "cuda_runtime.h"))
            and os.isfile(path.join(root, "lib", "x64", "cudart.lib"))
    end
    local sdk = get_config("cuda") or os.getenv("CUDA_PATH")
    sdk = sdk and path.absolute(sdk, project_root)
    if installed(sdk) then
        return sdk
    end
    for _, dir in ipairs(path.splitenv(os.getenv("PATH") or "")) do
        dir = path.absolute(dir, project_root)
        if os.isfile(path.join(dir, "nvcc.exe")) and installed(path.directory(dir)) then
            return path.directory(dir)
        end
    end
end

local mode = get_config("rt_cuda") or "detect"
local cuda = mode ~= "off" and cuda_sdk()

local function optix_headers()
    local sdk = os.getenv("OptiX_ROOT") or os.getenv("OPTIX_PATH")
    local roots = sdk and { path.absolute(sdk, project_root) }
        or os.dirs(
            path.join(
                path.absolute(os.getenv("ProgramData") or "C:/ProgramData", project_root),
                "NVIDIA Corporation",
                "OptiX SDK*"
            )
        )
    for _, root in ipairs(roots) do
        if os.isfile(path.join(root, "include", "optix.h")) then
            return path.join(root, "include")
        end
    end
end

local function sphere_simd()
    if is_config("rt_sphere_simd", "zig") then
        return true
    end
    if is_plat("windows") and is_arch("x64") and not is_config("rt_sphere_simd", "cpp") then
        for _, dir in ipairs(path.splitenv(os.getenv("PATH") or "")) do
            if os.isfile(path.join(path.absolute(dir, project_root), "zig.exe")) then
                return true
            end
        end
    end
    return false
end

-- Shared by the target declaration files through Xmake's interpreter scope.
peanut_build = {
    cuda_mode = mode,
    cuda = cuda,
    optix = cuda and optix_headers(),
    vulkan_sdk = path.absolute(os.getenv("VULKAN_SDK") or ".", project_root),
    peanut_ready = os.isfile(path.join(project_root, "Peanut/Peanut/src/Peanut/Application.cpp"))
        and os.isfile(path.join(project_root, "Peanut/xmake/compositor.lua")),
    sphere_simd = sphere_simd(),
}

function peanut_build.add_cuda_archs()
    for _, arch in ipairs({ "75", "86", "89", "120" }) do
        add_cugencodes("compute_" .. arch, "sm_" .. arch)
    end
end
