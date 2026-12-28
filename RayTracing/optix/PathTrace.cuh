#pragma once

#include "Bsdf.h"
#include "Environment.cuh"
#include "Integrator.cuh"
#include "LaunchParams.h"
#include "Lighting.cuh"
#include "Materials.cuh"

namespace rt::path
{
	using namespace rt::lighting;

	__device__ inline float Uniform(env::Random& rng)
	{
		return static_cast<float>(rng.Next() >> 8) * 0x1p-24f;
	}

	// Power heuristic for one NEE proposal and one BSDF proposal.
	__device__ inline double Power(double a, double b)
	{
		if (a <= 0)
			return 0;
		const double ratio = b / a;
		return 1.0 / (1.0 + ratio * ratio);
	}

	struct Spectrum
	{
		double x, y, z;

		__device__ Spectrum Product(Vec3 c, double w) const
		{
			return {x * c.x * w, y * c.y * w, z * c.z * w};
		}

		__device__ void Accumulate(Spectrum value)
		{
			x += value.x;
			y += value.y;
			z += value.z;
		}
	};

	__device__ inline Spectrum Direct(const MaterialSample& m, Vec3 wo, Vec3 ng, Spectrum throughput,
		LightSample light)
	{
		if (!(light.pdf > 0) || Dot(ng, light.wi) <= 0)
			return {};
		const float cosine = Dot(m.normal, light.wi);
		if (cosine <= 0)
			return {};
		const auto f = bsdf::Evaluate(m, wo, light.wi);
		const double weight = Power(light.pdf, f.pdf) * cosine / light.pdf;
		return throughput.Product(f.value, weight).Product(light.radiance, 1);
	}

	__device__ inline Spectrum Invalid()
	{
		const auto bad = env::InvalidLighting();
		return {bad.x, bad.y, bad.z};
	}

	// Each surface samples both disjoint light domains: a sky direction and,
	// if present, one triangle. A BSDF escape competes only with the sky;
	// an emissive surface hit competes only with its own triangle's density.
	__device__ inline Spectrum Integrate(const LaunchParams& launch, ProbeRay ray, unsigned index, env::Random& rng)
	{
		const auto& sky = launch.environment;
		const auto& path = launch.path;
		Spectrum result{}, beta{1, 1, 1};
		double previousPdf = 0;
		Vec3 previousPoint{};
		launch.hits[index] = {};
		for (unsigned depth = 0; depth <= path.bounces; ++depth)
		{
			integrator::TraceSurface(launch, ray, index);
			const auto hit = launch.hits[index];
			if (hit.hit > 1 || (hit.hit && !isfinite(hit.t)))
				return Invalid();
			if (!hit.hit || (!depth && sky.maxDistance > 0 && hit.t > sky.maxDistance))
			{
				const auto& texel = env::Lookup(sky, ray.direction, sqrt(Distance2(ray.direction)));
				result.Accumulate(beta.Product(texel.radiance, depth ? Power(previousPdf, texel.pdf) : 1));
				break;
			}

			const auto p = sky.output[index];
			const auto m = launch.samples[index];
			if (!env::Finite(p) || !env::Finite(m.normal) || !env::Finite(hit.worldNormal))
				return Invalid();
			const Vec3 wo = Scale(Unit(ray.direction), -1);
			const Vec3 ng = Dot(wo, hit.worldNormal) < 0 ? Scale(hit.worldNormal, -1) : hit.worldNormal;
			double emissionWeight = 1;
			if (depth && (m.emissive.x > 0 || m.emissive.y > 0 || m.emissive.z > 0))
			{
				if (const auto* light = FindLight(path, hit))
				{
					// Keep the ray's local displacement, including its origin offset.
					const Vec3 delta = Add(Sub(ray.origin, previousPoint), Scale(ray.direction, hit.t));
					emissionWeight = Power(previousPdf, TrianglePdf(*light, Unit(delta), Distance2(delta)));
				}
			}
			result.Accumulate(beta.Product(m.emissive, emissionWeight));
			if (depth == path.bounces || Dot(wo, m.normal) <= 0)
				break;

			const Vec3 origin = integrator::OffsetOrigin(p, ng);
			Vec3 wi;
			const auto* texel = env::SampleSky(sky, rng, wi);
			if (!texel)
				return Invalid();
			if (Dot(m.normal, wi) > 0 && Dot(ng, wi) > 0 && integrator::Visible(launch.scene, origin, wi))
				result.Accumulate(Direct(m, wo, ng, beta, {wi, texel->radiance, texel->pdf}));
			if (path.lightCount)
				result.Accumulate(Direct(m, wo, ng, beta, SampleTriangle(launch, hit, p, origin, rng)));

			const float choice = Uniform(rng);
			const float u = Uniform(rng);
			const Vec3 next = bsdf::Sample(m, wo, choice, u, Uniform(rng));
			const float cosine = Dot(m.normal, next);
			if (cosine <= 0 || Dot(ng, next) <= 0)
				break;
			const auto f = bsdf::Evaluate(m, wo, next);
			if (!(f.pdf > 0) || !isfinite(f.pdf) || !env::Finite(f.value))
				return Invalid();
			beta = beta.Product(f.value, static_cast<double>(cosine) / f.pdf);
			previousPdf = f.pdf;
			previousPoint = p;
			ray = {origin, next};

			if (depth >= 2)
			{
				const double survival = fmin(0.95, fmax(beta.x, fmax(beta.y, beta.z)));
				if (rng.UnitOpen() >= survival)
					break;
				beta = beta.Product({1, 1, 1}, 1 / survival);
			}
		}
		return result;
	}

	__device__ inline ProbeRay Jitter(ProbeRay center, const PathLaunch& path, float x, float y)
	{
		return {
			Add(center.origin, Add(Scale(path.dx.origin, x), Scale(path.dy.origin, y))),
			Add(center.direction, Add(Scale(path.dx.direction, x), Scale(path.dy.direction, y)))
		};
	}

	__device__ inline void RenderPixel(const LaunchParams& launch, ProbeRay center, unsigned index)
	{
		const auto& sky = launch.environment;
		const auto& path = launch.path;
		const unsigned pixel = sky.firstPixel + index;
		auto* rgb = path.accumulation + 3ull * index;
		Spectrum sum{};
		if (path.firstSample)
			sum = {rgb[0], rgb[1], rgb[2]};
		const unsigned end = path.firstSample + sky.samples;
		for (unsigned s = path.firstSample; s < end; ++s)
		{
			// Independent of launch tiling, batch size and the preceding path length.
			env::Random rng{(static_cast<unsigned long long>(sky.seed) << 32) | pixel};
			rng.state ^= 0xd1b54a32d192ed03ull * (s + 1);
			const float x = Uniform(rng) - 0.5f;
			const float y = Uniform(rng) - 0.5f;
			const auto ray = Jitter(center, path, x, y);
			sum.Accumulate(Integrate(launch, ray, index, rng));
		}
		rgb[0] = sum.x;
		rgb[1] = sum.y;
		rgb[2] = sum.z;
		sky.output[index] = {static_cast<float>(sum.x / end), static_cast<float>(sum.y / end),
			static_cast<float>(sum.z / end)};
	}
}
