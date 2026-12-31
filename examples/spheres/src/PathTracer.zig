const lane_count = 8;
const F = @Vector(lane_count, f32);
const I = @Vector(lane_count, i32);
const U = @Vector(lane_count, u32);
const Mask = @Vector(lane_count, bool);
const lanes: U = .{ 0, 1, 2, 3, 4, 5, 6, 7 };

const pi: f32 = 3.14159265358979323846;
const self_intersection_epsilon = 0.0001;
const denominator_epsilon = 0.0001;
const roughness_min = 0.001;
const ndot_min = 0.001;
const roulette_threshold = 0.001;
const spec_denominator_epsilon = 0.001;
const onb_threshold = 0.9999;
const bvh_stack_depth = 64;

// C++ provides a nonempty BVH and valid SoA indices. The pixel arrays use
// absolute indices, including for chunks that start inside the image.
pub const TraceData = extern struct {
    camPosX: f32,
    camPosY: f32,
    camPosZ: f32,
    rayDirX: [*]const f32,
    rayDirY: [*]const f32,
    rayDirZ: [*]const f32,

    sphPosX: [*]const f32,
    sphPosY: [*]const f32,
    sphPosZ: [*]const f32,
    sphRadius: [*]const f32,
    sphMatIdx: [*]const i32,

    matAlbedoR: [*]const f32,
    matAlbedoG: [*]const f32,
    matAlbedoB: [*]const f32,
    matRoughness: [*]const f32,
    matMetallic: [*]const f32,
    matEmissionR: [*]const f32,
    matEmissionG: [*]const f32,
    matEmissionB: [*]const f32,
    matEmissionPower: [*]const f32,

    outputR: [*]f32,
    outputG: [*]f32,
    outputB: [*]f32,
    outputA: [*]f32,

    bvhMinX: [*]const f32,
    bvhMinY: [*]const f32,
    bvhMinZ: [*]const f32,
    bvhMaxX: [*]const f32,
    bvhMaxY: [*]const f32,
    bvhMaxZ: [*]const f32,
    bvhLeftFirst: [*]const i32,
    bvhCount: [*]const i32,
    bvhSphereIndices: [*]const i32,
    frameIndex: u32,
    maxBounces: i32,
};

comptime {
    if (@sizeOf(TraceData) != 264) @compileError("TraceData size must match C++");
    if (@offsetOf(TraceData, "rayDirX") != 16) @compileError("rayDirX offset must match C++");
    if (@offsetOf(TraceData, "outputR") != 152) @compileError("outputR offset must match C++");
    if (@offsetOf(TraceData, "frameIndex") != 256) @compileError("frameIndex offset must match C++");
}

inline fn f(value: f32) F {
    return @splat(value);
}

inline fn both(a: Mask, b: Mask) Mask {
    return @select(bool, a, b, @as(Mask, @splat(false)));
}

inline fn either(a: Mask, b: Mask) Mask {
    return @select(bool, a, @as(Mask, @splat(true)), b);
}

inline fn negated(a: Mask) Mask {
    return @select(bool, a, @as(Mask, @splat(false)), @as(Mask, @splat(true)));
}

// Fuse only the indicated multiply-adds, with one rounding per fused operation.
// Keep ordinary division strict.
inline fn madd(a: F, b: F, c: F) F {
    return @mulAdd(F, a, b, c);
}

inline fn max(a: F, b: F) F {
    return @select(f32, a > b, a, b);
}

inline fn min(a: F, b: F) F {
    return @select(f32, a < b, a, b);
}

const Vec3 = struct {
    x: F,
    y: F,
    z: F,

    inline fn splat(x: f32, y: f32, z: f32) Vec3 {
        return .{ .x = f(x), .y = f(y), .z = f(z) };
    }

    inline fn blend(mask: Mask, yes: Vec3, no: Vec3) Vec3 {
        return .{
            .x = @select(f32, mask, yes.x, no.x),
            .y = @select(f32, mask, yes.y, no.y),
            .z = @select(f32, mask, yes.z, no.z),
        };
    }

    inline fn scale(v: Vec3, factor: F) Vec3 {
        return .{ .x = v.x * factor, .y = v.y * factor, .z = v.z * factor };
    }

    inline fn dot(a: Vec3, b: Vec3) F {
        return madd(a.z, b.z, madd(a.y, b.y, a.x * b.x));
    }

    inline fn normalize(v: Vec3) Vec3 {
        const len_sq = v.dot(v);
        const nonzero = len_sq > f(0);
        // Refine the AVX reciprocal-square-root estimate with one Newton step.
        const x = @select(f32, nonzero, len_sq, f(1));
        const estimate = asm ("vrsqrtps %[x], %[result]"
            : [result] "=x" (-> F),
            : [x] "x" (x),
        );
        const inv = (estimate * madd(-estimate, x * estimate, f(3))) * f(0.5);
        return v.scale(@select(f32, nonzero, inv, f(1)));
    }
};

inline fn randomFloat(seed: *U, active: Mask) F {
    const state = seed.* *% @as(U, @splat(747796405)) +% @as(U, @splat(2891336453));
    const shift: @Vector(lane_count, u5) = @intCast((state >> @splat(28)) + @as(U, @splat(4)));
    const word = ((state >> shift) ^ state) *% @as(U, @splat(277803737));
    const next = (word >> @splat(22)) ^ word;
    seed.* = @select(u32, active, next, seed.*);
    const positive: I = @bitCast(next & @as(U, @splat(0x7fffffff)));
    return @as(F, @floatFromInt(positive)) * f(0x1p-32);
}

const SinCos = struct { sin: F, cos: F };

// Reduce to [0, pi/2] for the f32 polynomials. The PCG float keeps 31 bits
// then scales by 2^-32, so phi is in [0, pi].
// Evaluate each polynomial once and select both results by quadrant.
inline fn sinCos(phi: F) SinCos {
    const quadrant_float = @floor(phi * f(0x1.45f306p-1));
    const quadrant: I = @intFromFloat(quadrant_float);
    const x = madd(quadrant_float, f(-pi / 2), phi);
    const x2 = x * x;

    const sin_poly = horner(x2, 0xb2d70013, 0x363938a8, 0xb9501096, 0x3c088898, 0xbe2aaaab) * x;
    const cos_poly = horner(x2, 0xb48b634d, 0x37cfab9c, 0xbab60981, 0x3d2aaaa4, 0xbf000000);
    const odd = (quadrant & @as(I, @splat(1))) != @as(I, @splat(0));
    const sin_value = @select(f32, odd, cos_poly, sin_poly);
    const cos_value = @select(f32, odd, sin_poly, cos_poly);
    return .{
        .sin = @select(f32, quadrant >= @as(I, @splat(2)), -sin_value, sin_value),
        .cos = @select(f32, quadrant >= @as(I, @splat(1)), -cos_value, cos_value),
    };
}

inline fn horner(x: F, a: u32, b: u32, c: u32, d: u32, e: u32) F {
    const p1 = madd(x, f(@bitCast(a)), f(@bitCast(b)));
    const p2 = madd(x, p1, f(@bitCast(c)));
    const p3 = madd(x, p2, f(@bitCast(d)));
    const p4 = madd(x, p3, f(@bitCast(e)));
    return madd(x, p4, f(1));
}

inline fn sampleVndf(wo: Vec3, a: F, r1: F, r2: F, active: Mask) Vec3 {
    // Stretch the outgoing direction, then build the tangent frame.
    const stretched: Vec3 = .{ .x = a * wo.x, .y = a * wo.y, .z = wo.z };
    const vh_len = @sqrt(@select(f32, active, stretched.dot(stretched), f(1)));
    const vh: Vec3 = .{ .x = stretched.x / vh_len, .y = stretched.y / vh_len, .z = stretched.z / vh_len };
    const tilted = both(active, vh.z < f(onb_threshold));
    const t1_len_sq = madd(vh.x, vh.x, vh.y * vh.y);
    const t1_len = @sqrt(@select(f32, tilted, t1_len_sq, f(1)));
    const t1: Vec3 = .{
        .x = @select(f32, tilted, -vh.y / t1_len, f(1)),
        .y = @select(f32, tilted, vh.x / t1_len, f(0)),
        .z = f(0),
    };
    const t2: Vec3 = .{
        .x = madd(-vh.z, t1.y, vh.y * t1.z),
        .y = madd(-vh.x, t1.z, vh.z * t1.x),
        .z = madd(-vh.y, t1.x, vh.x * t1.y),
    };

    const r = @sqrt(r1);
    const angle = sinCos(f(2 * pi) * r2);
    const disk_x = r * angle.cos;
    const s = f(0.5) * (f(1) + vh.z);
    const disk_x_rem = madd(-disk_x, disk_x, f(1));
    const disk_y = madd(f(1) - s, @sqrt(max(disk_x_rem, f(0))), s * (r * angle.sin));
    const disk_z = @sqrt(max(madd(-disk_y, disk_y, disk_x_rem), f(0)));

    const nh: Vec3 = .{
        .x = madd(disk_z, vh.x, madd(disk_y, t2.x, disk_x * t1.x)),
        .y = madd(disk_z, vh.y, madd(disk_y, t2.y, disk_x * t1.y)),
        .z = madd(disk_z, vh.z, madd(disk_y, t2.z, disk_x * t1.z)),
    };
    const unstretched: Vec3 = .{ .x = a * nh.x, .y = a * nh.y, .z = max(f(0), nh.z) };
    return unstretched.normalize();
}

inline fn ggxD(ndoth: F, a2: F) F {
    const d = madd(ndoth * ndoth, a2 - f(1), f(1));
    return a2 / (f(pi) * d * d);
}

inline fn ggxG1(ndot: F, a2: F) F {
    const denom = ndot + @sqrt(madd(ndot * ndot, f(1) - a2, a2));
    return (f(2) * ndot) / max(denom, f(denominator_epsilon));
}

inline fn updateWeight(weight: F, albedo: F, metallic: F, t5: F, dg: F, denom: F, ndotl: F, pdf: F) F {
    const f0 = madd(albedo - f(0.04), metallic, f(0.04));
    const fresnel = madd(f(1) - f0, t5, f0);
    const spec = dg * fresnel / denom;
    const kd = (f(1) - fresnel) * (f(1) - metallic);
    const diff = kd * albedo / f(pi);
    const bsdf = (spec + diff) * ndotl;
    return weight * (bsdf / pdf);
}

inline fn invDirection(d: F) F {
    const nonzero = d != f(0);
    return @select(f32, nonzero, f(1) / @select(f32, nonzero, d, f(1)), f(1e30));
}

const Interval = struct { near: F, far: F };

inline fn slab(lo: f32, hi: f32, orig: F, inv: F, negative: Mask) Interval {
    const a = (f(lo) - orig) * inv;
    const b = (f(hi) - orig) * inv;
    return .{ .near = @select(f32, negative, b, a), .far = @select(f32, negative, a, b) };
}

const Hit = struct { object: I, distance: F };

fn traceBvh(data: *const TraceData, origin: Vec3, direction: Vec3, paths: Mask) Hit {
    const ix = invDirection(direction.x);
    const iy = invDirection(direction.y);
    const iz = invDirection(direction.z);
    const nx = ix < f(0);
    const ny = iy < f(0);
    const nz = iz < f(0);
    const a = direction.dot(direction);
    const twice_a = f(2) * a;
    const four_a = f(4) * a;

    var hit: Hit = .{ .object = @splat(-1), .distance = f(1e30) };
    // One left-first DFS stack per packet. Median splits of i32-indexed
    // geometry use fewer than 64 slots; each pending node owns a lane mask.
    var nodes: [bvh_stack_depth]i32 = undefined;
    var masks: [bvh_stack_depth]I = undefined;
    nodes[0] = 0;
    masks[0] = @select(i32, paths, @as(I, @splat(-1)), @as(I, @splat(0)));
    var depth: usize = 1;
    while (depth > 0) {
        depth -= 1;
        const node: usize = @intCast(nodes[depth]);
        const x = slab(data.bvhMinX[node], data.bvhMaxX[node], origin.x, ix, nx);
        const y = slab(data.bvhMinY[node], data.bvhMaxY[node], origin.y, iy, ny);
        const z = slab(data.bvhMinZ[node], data.bvhMaxZ[node], origin.z, iz, nz);
        const t_min = max(max(x.near, y.near), z.near);
        const t_max = min(min(x.far, y.far), z.far);
        const culled = either(either(t_min > t_max, t_max < f(0)), t_min > hit.distance);
        const active = both(masks[depth] != @as(I, @splat(0)), negated(culled));
        if (!@reduce(.Or, active)) continue;

        const left = data.bvhLeftFirst[node];
        const count = data.bvhCount[node];
        if (left >= 0) {
            // Push right first so that the left child wins equal-distance ties.
            const bits = @select(i32, active, @as(I, @splat(-1)), @as(I, @splat(0)));
            nodes[depth] = count;
            masks[depth] = bits;
            nodes[depth + 1] = left;
            masks[depth + 1] = bits;
            depth += 2;
            continue;
        }

        const first: usize = @intCast(~left);
        const leaf_end = first + @as(usize, @intCast(count));
        for (first..leaf_end) |index| {
            const sphere = data.bvhSphereIndices[index];
            const s: usize = @intCast(sphere);
            const offset: Vec3 = .{
                .x = origin.x - f(data.sphPosX[s]),
                .y = origin.y - f(data.sphPosY[s]),
                .z = origin.z - f(data.sphPosZ[s]),
            };
            const radius = data.sphRadius[s];
            const b = f(2) * offset.dot(direction);
            const c = offset.dot(offset) - f(radius * radius);
            const disc = madd(b, b, -(four_a * c));
            const candidate = both(active, disc > f(0));
            if (!@reduce(.Or, candidate)) continue;

            const distance = (-b - @sqrt(@select(f32, candidate, disc, f(0)))) /
                @select(f32, candidate, twice_a, f(1));
            const closer = both(candidate, both(distance > f(0), distance < hit.distance));
            hit.distance = @select(f32, closer, distance, hit.distance);
            hit.object = @select(i32, closer, @as(I, @splat(sphere)), hit.object);
        }
    }
    return hit;
}

const Surface = struct {
    center: Vec3 = Vec3.splat(0, 0, 0),
    emission: Vec3 = Vec3.splat(0, 0, 0),
    albedo: Vec3 = Vec3.splat(0, 0, 0),
    roughness: F = f(roughness_min),
    metallic: F = f(0),
};

inline fn loadSurface(data: *const TraceData, objects: I, active: Mask) Surface {
    var surface: Surface = .{};
    var remaining = active;
    while (@reduce(.Or, remaining)) {
        // Only pull an index from a hit lane. Load the sphere/material once
        // and broadcast to all remaining lanes that hit the same object.
        const first = @ctz(@as(u8, @bitCast(remaining)));
        const indices: [lane_count]i32 = objects;
        const object = indices[first];
        const group = both(remaining, objects == @as(I, @splat(object)));
        remaining = both(remaining, negated(group));

        const s: usize = @intCast(object);
        const m: usize = @intCast(data.sphMatIdx[s]);
        const power = data.matEmissionPower[m];
        const roughness = data.matRoughness[m];
        surface.center = Vec3.blend(group, Vec3.splat(data.sphPosX[s], data.sphPosY[s], data.sphPosZ[s]), surface.center);
        surface.emission = Vec3.blend(group, Vec3.splat(
            data.matEmissionR[m] * power,
            data.matEmissionG[m] * power,
            data.matEmissionB[m] * power,
        ), surface.emission);
        surface.albedo = Vec3.blend(group, Vec3.splat(data.matAlbedoR[m], data.matAlbedoG[m], data.matAlbedoB[m]), surface.albedo);
        surface.roughness = @select(f32, group, f(if (roughness > roughness_min) roughness else roughness_min), surface.roughness);
        surface.metallic = @select(f32, group, f(data.matMetallic[m]), surface.metallic);
    }
    return surface;
}

fn tracePacket(data: *const TraceData, initial_dirs: Vec3, first: u32, valid: Mask) Vec3 {
    var origin = Vec3.splat(data.camPosX, data.camPosY, data.camPosZ);
    var direction = initial_dirs;
    var light = Vec3.splat(0, 0, 0);
    var weight = Vec3.splat(1, 1, 1);
    var seed = (@as(U, @splat(first)) +% lanes) *% @as(U, @splat(data.frameIndex));
    var active = valid;
    var bounce: i32 = 0;
    while (bounce < data.maxBounces) : (bounce += 1) {
        seed +%= @as(U, @splat(@intCast(bounce)));
        const hit = traceBvh(data, origin, direction, active);
        active = both(active, hit.object >= @as(I, @splat(0)));
        if (!@reduce(.Or, active)) break;

        const surface = loadSurface(data, hit.object, active);
        const local_pos: Vec3 = .{
            .x = madd(direction.x, hit.distance, origin.x - surface.center.x),
            .y = madd(direction.y, hit.distance, origin.y - surface.center.y),
            .z = madd(direction.z, hit.distance, origin.z - surface.center.z),
        };
        const normal_len = @sqrt(local_pos.dot(local_pos));
        const has_normal = normal_len > f(0);
        const normal = local_pos.scale(f(1) / @select(f32, has_normal, normal_len, f(1)));
        light = Vec3.blend(active, .{
            .x = madd(weight.x, surface.emission.x, light.x),
            .y = madd(weight.y, surface.emission.y, light.y),
            .z = madd(weight.z, surface.emission.z, light.z),
        }, light);

        if (bounce > 2) {
            const p = madd(f(0.0722), weight.z, madd(f(0.7152), weight.y, f(0.2126) * weight.x));
            active = both(active, negated(p < f(roulette_threshold)));
            const roll = both(active, p < f(1));
            if (@reduce(.Or, roll)) {
                const sample = randomFloat(&seed, roll);
                active = both(active, negated(both(roll, sample > p)));
            }
            if (!@reduce(.Or, active)) break;
            weight = weight.scale(f(1) / @select(f32, active, p, f(1)));
        }

        origin = .{
            .x = madd(normal.x, f(self_intersection_epsilon), local_pos.x + surface.center.x),
            .y = madd(normal.y, f(self_intersection_epsilon), local_pos.y + surface.center.y),
            .z = madd(normal.z, f(self_intersection_epsilon), local_pos.z + surface.center.z),
        };

        // Duff et al. orthonormal basis, including the original sign at z = 0.
        const sign = @select(f32, normal.z > f(0), f(1), f(-1));
        const basis_a = f(-1) / (sign + normal.z);
        const basis_b = normal.x * normal.y * basis_a;
        const u: Vec3 = .{
            .x = madd(sign * normal.x * normal.x, basis_a, f(1)),
            .y = sign * basis_b,
            .z = -sign * normal.x,
        };
        const v: Vec3 = .{
            .x = basis_b,
            .y = madd(normal.y * normal.y, basis_a, sign),
            .z = -normal.y,
        };
        const wo: Vec3 = .{ .x = -direction.x, .y = -direction.y, .z = -direction.z };
        const local_wo: Vec3 = .{ .x = u.dot(wo), .y = v.dot(wo), .z = normal.dot(wo) };
        const a = surface.roughness * surface.roughness;
        const r1 = randomFloat(&seed, active);
        const r2 = randomFloat(&seed, active);
        const h = sampleVndf(local_wo, a, r1, r2, active);
        const ndoth = max(h.z, f(ndot_min));
        const wodoth_signed = local_wo.dot(h);
        const twice_wodoth = f(2) * wodoth_signed;
        const local_wi: Vec3 = .{
            .x = madd(twice_wodoth, h.x, -local_wo.x),
            .y = madd(twice_wodoth, h.y, -local_wo.y),
            .z = madd(twice_wodoth, h.z, -local_wo.z),
        };
        const ndotl = max(local_wi.z, f(ndot_min));
        const ndotv = max(local_wo.z, f(ndot_min));
        const wi: Vec3 = .{
            .x = madd(normal.x, local_wi.z, madd(v.x, local_wi.y, u.x * local_wi.x)),
            .y = madd(normal.y, local_wi.z, madd(v.y, local_wi.y, u.y * local_wi.x)),
            .z = madd(normal.z, local_wi.z, madd(v.z, local_wi.y, u.z * local_wi.x)),
        };
        direction = wi.normalize();

        const wodoth = @select(f32, wodoth_signed < f(0), -wodoth_signed, wodoth_signed);
        const t = max(f(1) - wodoth, f(0));
        const t5 = t * t * t * t * t;
        const a2 = a * a;
        const d = ggxD(ndoth, a2);
        const g1_v = ggxG1(ndotv, a2);
        const g = g1_v * ggxG1(ndotl, a2);
        const denom = madd(f(4) * ndotl, ndotv, f(spec_denominator_epsilon));
        const pdf = max(g1_v * d / madd(f(4), ndotv, f(spec_denominator_epsilon)), f(ndot_min));
        const dg = d * g;
        weight = .{
            .x = updateWeight(weight.x, surface.albedo.x, surface.metallic, t5, dg, denom, ndotl, pdf),
            .y = updateWeight(weight.y, surface.albedo.y, surface.metallic, t5, dg, denom, ndotl, pdf),
            .z = updateWeight(weight.z, surface.albedo.z, surface.metallic, t5, dg, denom, ndotl, pdf),
        };
    }
    return light;
}

inline fn loadTail(src: [*]const f32, first: usize, count: u32, fill: f32) F {
    var values: [lane_count]f32 = @splat(fill);
    inline for (0..lane_count - 1) |lane| {
        if (lane < count) values[lane] = src[first + lane];
    }
    return values;
}

export fn peanut_trace_pixels(data: *const TraceData, begin: u32, end: u32) void {
    if (begin >= end) return;
    var first = begin;
    while (end - first >= lane_count) : (first += lane_count) {
        const direction: Vec3 = .{
            .x = data.rayDirX[first..][0..lane_count].*,
            .y = data.rayDirY[first..][0..lane_count].*,
            .z = data.rayDirZ[first..][0..lane_count].*,
        };
        const light = tracePacket(data, direction, first, @splat(true));
        data.outputR[first..][0..lane_count].* = light.x;
        data.outputG[first..][0..lane_count].* = light.y;
        data.outputB[first..][0..lane_count].* = light.z;
        data.outputA[first..][0..lane_count].* = @splat(1);
    }

    const tail = end - first;
    if (tail == 0) return;
    const direction: Vec3 = .{
        .x = loadTail(data.rayDirX, first, tail, 0),
        .y = loadTail(data.rayDirY, first, tail, 0),
        .z = loadTail(data.rayDirZ, first, tail, 1),
    };
    const light = tracePacket(data, direction, first, lanes < @as(U, @splat(tail)));
    const red: [lane_count]f32 = light.x;
    const green: [lane_count]f32 = light.y;
    const blue: [lane_count]f32 = light.z;
    for (0..tail) |lane| {
        data.outputR[first + lane] = red[lane];
        data.outputG[first + lane] = green[lane];
        data.outputB[first + lane] = blue[lane];
        data.outputA[first + lane] = 1;
    }
}
