#include "TracePipeline.h"
#include "LaunchParams.h"

#include <optix_function_table_definition.h>

#include <fstream>
#include <iterator>

#if OPTIX_VERSION < 90100
#error peanut-cli requires the OptiX 9.1 SDK or newer
#endif

namespace rt::detail
{
namespace
{
struct alignas(OPTIX_SBT_RECORD_ALIGNMENT) Record
{
    char header[OPTIX_SBT_RECORD_HEADER_SIZE];
};
}

void TracePipeline::Device::Init()
{
    CUDA(cuInit(0));
    CUDA(cuDeviceGet(&ordinal, 0));
    CUDA(cuDevicePrimaryCtxRetain(&context, ordinal));
    CUDA(cuCtxPushCurrent(context));
    pushed = true;

    char name[256]{};
    CUDA(cuDeviceGetName(name, sizeof(name), ordinal));
    static const OptixResult init = optixInit();
    Check(init, "optixInit");
    std::fprintf(stderr, "[OptiX] device=%s SDK=%d\n", name, OPTIX_VERSION);
}

TracePipeline::Device::~Device()
{
    if (pushed)
    {
        CUcontext popped{};
        Release(cuCtxPopCurrent(&popped), "cuCtxPopCurrent");
    }
    if (context)
        Release(cuDevicePrimaryCtxRelease(ordinal), "cuDevicePrimaryCtxRelease");
}

TracePipeline::OptixObjects::~OptixObjects()
{
    if (pipeline)
        Release(optixPipelineDestroy(pipeline), "optixPipelineDestroy");
    for (auto group : groups)
        if (group)
            Release(optixProgramGroupDestroy(group), "optixProgramGroupDestroy");
    if (module)
        Release(optixModuleDestroy(module), "optixModuleDestroy");
    if (context)
        Release(optixDeviceContextDestroy(context), "optixDeviceContextDestroy");
}

TracePipeline::TracePipeline(const std::filesystem::path& file)
{
    std::ifstream input(file, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot open Probe.ptx next to peanut.exe");
    const std::string ptx(std::istreambuf_iterator<char>{input}, {});
    if (ptx.empty() || input.bad())
        throw std::runtime_error("Cannot read Probe.ptx");

    m_Device.Init();
    OPTIX(optixDeviceContextCreate(m_Device.context, nullptr, &m_Optix.context));
    OptixModuleCompileOptions options{};
    OptixPipelineCompileOptions compile{};
    compile.traversableGraphFlags = OPTIX_TRAVERSABLE_GRAPH_FLAG_ALLOW_SINGLE_LEVEL_INSTANCING;
    compile.usesPrimitiveTypeFlags = static_cast<unsigned>(OPTIX_PRIMITIVE_TYPE_FLAGS_TRIANGLE);
    compile.numPayloadValues = 1; // Linear output index
    compile.numAttributeValues = 2;
    compile.pipelineLaunchParamsVariableName = "params";
    compile.pipelineLaunchParamsSizeInBytes = sizeof(LaunchParams);

    char log[4096]{};
    size_t size = sizeof(log) - 1;
    Check(optixModuleCreate(m_Optix.context, &options, &compile, ptx.data(), ptx.size(), log, &size, &m_Optix.module),
          "optixModuleCreate", log);

    OptixProgramGroupDesc programs[3]{};
    programs[0].kind = OPTIX_PROGRAM_GROUP_KIND_RAYGEN;
    programs[0].raygen = {m_Optix.module, "__raygen__probe"};
    programs[1].kind = OPTIX_PROGRAM_GROUP_KIND_MISS;
    programs[1].miss = {m_Optix.module, "__miss__probe"};
    programs[2].kind = OPTIX_PROGRAM_GROUP_KIND_HITGROUP;
    programs[2].hitgroup.moduleCH = m_Optix.module;
    programs[2].hitgroup.entryFunctionNameCH = "__closesthit__probe";
    programs[2].hitgroup.moduleAH = m_Optix.module;
    programs[2].hitgroup.entryFunctionNameAH = "__anyhit__material";
    OptixProgramGroupOptions groupOptions{};
    size = sizeof(log) - 1;
    Check(optixProgramGroupCreate(m_Optix.context, programs, 3, &groupOptions, log, &size, m_Optix.groups),
          "optixProgramGroupCreate", log);

    OptixPipelineLinkOptions link{};
    link.maxTraceDepth = 1;
    link.maxTraversableGraphDepth = 2; // IAS -> GAS
    size = sizeof(log) - 1;
    Check(optixPipelineCreate(m_Optix.context, &compile, &link, m_Optix.groups, 3, log, &size, &m_Optix.pipeline),
          "optixPipelineCreate", log);
    OPTIX(optixPipelineSetStackSizeFromCallDepths(m_Optix.pipeline, 1, 0, 0, 0, 2));

    Record headers[3]{};
    for (unsigned i = 0; i < 3; ++i)
        OPTIX(optixSbtRecordPackHeader(m_Optix.groups[i], &headers[i]));
    m_Records.Upload(headers, sizeof(headers));
    m_Sbt.raygenRecord = m_Records.data;
    m_Sbt.missRecordBase = m_Records.data + sizeof(Record);
    m_Sbt.missRecordCount = 1;
    m_Sbt.missRecordStrideInBytes = sizeof(Record);
    m_Sbt.hitgroupRecordBase = m_Records.data + 2 * sizeof(Record);
    m_Sbt.hitgroupRecordCount = 1;
    m_Sbt.hitgroupRecordStrideInBytes = sizeof(Record);
}

void TracePipeline::Launch(const LaunchParams& launch, unsigned width, unsigned height)
{
    m_Params.Upload(&launch, sizeof(launch));
    OPTIX(optixLaunch(m_Optix.pipeline, nullptr, m_Params.data, sizeof(launch), &m_Sbt, width, height, 1));
    CUDA(cuStreamSynchronize(nullptr));
}
}
