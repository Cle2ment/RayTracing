#include "LaunchParams.h"
#include "PixelIndex.h"

extern "C" {
__constant__ rt::LaunchParams params;
}

extern "C" __global__ void __raygen__probe()
{
	const uint3 pixel = optixGetLaunchIndex();
	const uint3 dimensions = optixGetLaunchDimensions();
	unsigned index = rt::PixelIndex(pixel.x, pixel.y, dimensions.x);
	if (params.indicesOnly)
	{
		// Use a separate slot mapping so a bad production index is observable safely.
		const unsigned slot = pixel.x * dimensions.y + pixel.y;
		params.hits[slot].primitiveIndex = index;
		return;
	}
	const rt::ProbeRay ray = params.rays[index];
	optixTrace(params.scene,
		make_float3(ray.origin.x, ray.origin.y, ray.origin.z),
		make_float3(ray.direction.x, ray.direction.y, ray.direction.z),
		0.0f, 1.0e30f, 0.0f, 0xff, OPTIX_RAY_FLAG_DISABLE_ANYHIT, 0, 1, 0, index);
}

extern "C" __global__ void __miss__probe()
{
	params.hits[optixGetPayload_0()] = {};
}

static __forceinline__ __device__ float3 WorldEdge(rt::Vec3 a, rt::Vec3 b)
{
	return optixTransformVectorFromObjectToWorldSpace(make_float3(b.x - a.x, b.y - a.y, b.z - a.z));
}

extern "C" __global__ void __closesthit__probe()
{
	auto& hit = params.hits[optixGetPayload_0()];
	// Invalid geometry is not a miss. The host rejects this sentinel.
	hit.hit = 2;
	const unsigned instance = optixGetInstanceIndex();
	if (instance >= params.instanceCount)
		return;
	const auto& geometry = params.geometries[instance];
	const unsigned primitive = optixGetPrimitiveIndex();
	if (primitive >= geometry.triangleCount)
		return;
	const auto& tri = geometry.triangles[primitive];
	if (tri.indices[0] >= geometry.vertexCount || tri.indices[1] >= geometry.vertexCount
		|| tri.indices[2] >= geometry.vertexCount)
		return;
	const auto a = geometry.positions[tri.indices[0]];
	// Cross the transformed edges to preserve winding even for a mirrored instance.
	const float3 u = WorldEdge(a, geometry.positions[tri.indices[1]]);
	const float3 v = WorldEdge(a, geometry.positions[tri.indices[2]]);
	const float3 n = make_float3(u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x);
	const float scale = rsqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
	const float2 uv = optixGetTriangleBarycentrics();
	hit = {
		1, optixGetInstanceId(), primitive, optixGetRayTmax(),
		{1.0f - uv.x - uv.y, uv.x, uv.y}, {n.x * scale, n.y * scale, n.z * scale}
	};
}
