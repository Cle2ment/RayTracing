#pragma once

#include "Environment.h"
#include "Materials.cuh"

#include <cfloat>

namespace rt::env
{
	inline constexpr double kPi = 3.14159265358979323846;
	// A valid launch can have at most ~0u pixels, so this is not a pixel index.
	inline constexpr unsigned kShadowPayload = ~0u;

	struct Random
	{
		unsigned long long state;

		__device__ unsigned Next()
		{
			// SplitMix64: seed and absolute pixel index occupy separate halves of the key.
			auto z = (state += 0x9e3779b97f4a7c15ull);
			z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
			z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
			return static_cast<unsigned>((z ^ (z >> 31)) >> 32);
		}

		__device__ double UnitOpen()
		{
			return (static_cast<double>(Next()) + 0.5) * 0x1p-32;
		}

		__device__ unsigned UniformIndex(unsigned count)
		{
			// Multiply-high with rejection removes the bias for non-power-of-two tables.
			for (;;)
			{
				const auto product = static_cast<unsigned long long>(Next()) * count;
				const auto lo = static_cast<unsigned>(product);
				if (lo >= count || lo >= (0u - count) % count)
					return static_cast<unsigned>(product >> 32);
			}
		}
	};

	__device__ inline bool Finite(Vec3 v) { return isfinite(v.x) && isfinite(v.y) && isfinite(v.z); }

	__device__ inline Vec3 InvalidLighting()
	{
		const float invalid = __int_as_float(0x7fc00000);
		return {invalid, invalid, invalid};
	}

	__device__ inline Vec3 Background(const EnvironmentLaunch& env, Vec3 direction, double length)
	{
		double u = atan2(static_cast<double>(direction.z), static_cast<double>(direction.x)) / (2 * kPi);
		u -= floor(u);
		const double y = static_cast<double>(direction.y) / length;
		const double v = acos(fmax(-1.0, fmin(1.0, y))) / kPi;
		const unsigned col = min(static_cast<unsigned>(u * env.width), env.width - 1);
		const unsigned row = min(static_cast<unsigned>(v * env.height), env.height - 1);
		return env.texels[row * env.width + col].radiance;
	}

	__device__ inline Vec3 SampleDirection(const EnvironmentLaunch& env, unsigned texel, Random& rng)
	{
		const unsigned col = texel % env.width, row = texel / env.width;
		const double dPhi = 2 * kPi / env.width, dTheta = kPi / env.height;
		const double phi = (col + rng.UnitOpen()) * dPhi;
		// Uniform in cos(theta), not theta: the table PDF is per steradian.
		const double north = cos(row * dTheta), south = cos((row + 1.0) * dTheta);
		const double y = fma(rng.UnitOpen(), south - north, north);
		const double r = sqrt(fmax(0.0, (1.0 - y) * (1.0 + y)));
		double sinPhi, cosPhi;
		sincos(phi, &sinPhi, &cosPhi);
		return {static_cast<float>(r * cosPhi), static_cast<float>(y), static_cast<float>(r * sinPhi)};
	}

	// Reconstruct from the triangle, not origin + t * direction: the latter
	// loses small gaps with distant cameras. Add translation last, in double.
	__device__ inline Vec3 SurfacePoint(Vec3 a, Vec3 b, Vec3 c, Vec3 w)
	{
		const double u = w.y, v = w.z;
		const double x = a.x + u * (double(b.x) - a.x) + v * (double(c.x) - a.x);
		const double y = a.y + u * (double(b.y) - a.y) + v * (double(c.y) - a.y);
		const double z = a.z + u * (double(b.z) - a.z) + v * (double(c.z) - a.z);
		float m[12];
		optixGetObjectToWorldTransformMatrix(m);
		return {
			static_cast<float>(m[0] * x + m[1] * y + m[2] * z + m[3]),
			static_cast<float>(m[4] * x + m[5] * y + m[6] * z + m[7]),
			static_cast<float>(m[8] * x + m[9] * y + m[10] * z + m[11])
		};
	}

	__device__ inline float OffsetCoordinate(float p, float n)
	{
		// Just one representable step. Any-hit also excludes the source triangle.
		return n == 0 || !isfinite(p) ? p : nextafterf(p, n > 0 ? FLT_MAX : -FLT_MAX);
	}

	__device__ inline bool Visible(OptixTraversableHandle scene, Vec3 origin, Vec3 direction)
	{
		unsigned payload = kShadowPayload; // Occluded unless miss writes zero.
		optixTrace(scene, ToFloat3(origin), ToFloat3(direction), 0.0f, FLT_MAX, 0.0f, 0xff,
			OPTIX_RAY_FLAG_TERMINATE_ON_FIRST_HIT | OPTIX_RAY_FLAG_DISABLE_CLOSESTHIT,
			0, 1, 0, payload);
		return payload == 0;
	}

	__device__ inline Vec3 Shade(const EnvironmentLaunch& env, OptixTraversableHandle scene, const ProbeRay& ray,
		const ProbeHit& hit, const MaterialSample* sample, unsigned index)
	{
		const auto count = static_cast<unsigned long long>(env.width) * env.height;
		if (count == 0 || count > ~0u || !env.texels || !isfinite(env.maxDistance)
			|| hit.hit > 1 || !Finite(ray.direction) || !Finite(ray.origin))
			return InvalidLighting();
		const double dx = ray.direction.x, dy = ray.direction.y, dz = ray.direction.z;
		const double length = sqrt(dx * dx + dy * dy + dz * dz);
		if (!(length > 0.0))
			return InvalidLighting();
		if (!hit.hit)
			return Background(env, ray.direction, length);
		if (!isfinite(hit.t) || hit.t < 0.0f || !Finite(hit.barycentrics) || !Finite(hit.worldNormal)
			|| !(Dot(hit.worldNormal, hit.worldNormal) > 0.0f) || !sample
			|| !Finite(sample->normal) || !(Dot(sample->normal, sample->normal) > 0.0f)
			|| !Finite(sample->baseColor) || !Finite(sample->emissive) || !isfinite(sample->metallic)
			|| !isfinite(sample->alpha) || !isfinite(sample->roughness) || !isfinite(sample->occlusion))
			return InvalidLighting();
		// Camera rays are not normalized: t measures axial distance from the near plane.
		if (env.maxDistance > 0.0f && hit.t > env.maxDistance)
			return Background(env, ray.direction, length);
		if (env.samples == 0)
			return InvalidLighting();

		const float facing = Dot(hit.worldNormal, ray.direction);
		const auto ng = facing > 0.0f ? Scale(hit.worldNormal, -1.0f) : hit.worldNormal;
		// Closest-hit stored the surface point in this pixel's slot before
		// raygen replaces it with the final radiance.
		const Vec3 p = env.output[index];
		const Vec3 origin{OffsetCoordinate(p.x, ng.x), OffsetCoordinate(p.y, ng.y), OffsetCoordinate(p.z, ng.z)};
		if (!Finite(origin))
			return InvalidLighting();

		Random rng{(static_cast<unsigned long long>(env.seed) << 32) | (env.firstPixel + index)};
		double3 sum{};
		for (unsigned s = 0; s < env.samples; ++s)
		{
			const unsigned column = rng.UniformIndex(static_cast<unsigned>(count));
			const auto& entry = env.texels[column];
			if (!isfinite(entry.threshold))
				return InvalidLighting();
			const unsigned selected = rng.UnitOpen() < entry.threshold ? column : entry.alias;
			if (selected >= count)
				return InvalidLighting();
			const auto& texel = env.texels[selected];
			if (!(texel.pdf > 0.0f) || !isfinite(texel.pdf) || !Finite(texel.radiance))
				return InvalidLighting();
			const Vec3 wi = SampleDirection(env, selected, rng);
			const float cosine = Dot(sample->normal, wi);
			if (cosine <= 0.0f || Dot(ng, wi) <= 0.0f || !Visible(scene, origin, wi))
				continue;
			const double weight = static_cast<double>(cosine) / texel.pdf;
			sum.x += texel.radiance.x * weight;
			sum.y += texel.radiance.y * weight;
			sum.z += texel.radiance.z * weight;
		}
		const double diffuse = (1.0 - sample->metallic) / (kPi * env.samples);
		return {
			static_cast<float>(sample->emissive.x + sample->baseColor.x * diffuse * sum.x),
			static_cast<float>(sample->emissive.y + sample->baseColor.y * diffuse * sum.y),
			static_cast<float>(sample->emissive.z + sample->baseColor.z * diffuse * sum.z)
		};
	}
}
