const RgbeTexel = extern struct {
    r: f32,
    g: f32,
    b: f32,
    pdf: f32,
    threshold: f32,
    alias: u32,
};

comptime {
    if (@sizeOf(RgbeTexel) != 24 or @alignOf(RgbeTexel) != 4 or
        @offsetOf(RgbeTexel, "r") != 0 or @offsetOf(RgbeTexel, "g") != 4 or
        @offsetOf(RgbeTexel, "b") != 8 or @offsetOf(RgbeTexel, "pdf") != 12 or
        @offsetOf(RgbeTexel, "threshold") != 16 or @offsetOf(RgbeTexel, "alias") != 20)
        @compileError("Unexpected RGBE texel layout");
}

export fn peanut_decode_rgbe_zig(
    row: [*]const u8,
    width: u32,
    scales: *const [256]f64,
    output: [*]RgbeTexel,
) callconv(.c) void {
    const stride: usize = width;
    const green = row + stride;
    const blue = green + stride;
    const exponent = blue + stride;

    // Pair adjacent pixels so each f64 vector uses both lanes, including tiny scales.
    var x: usize = 0;
    while (x + 2 <= stride) : (x += 2) {
        const scales2: @Vector(2, f64) = .{ scales[exponent[x]], scales[exponent[x + 1]] };
        inline for (.{ row, green, blue }, .{ "r", "g", "b" }) |channel, field| {
            const values: @Vector(2, u8) = .{ channel[x], channel[x + 1] };
            const v: @Vector(2, f64) = @floatFromInt(values);
            const radiance: @Vector(2, f32) = @floatCast(v * scales2);
            @field(output[x], field) = radiance[0];
            @field(output[x + 1], field) = radiance[1];
        }
    }
    if (x < stride) {
        const scale = scales[exponent[x]];
        const bytes: @Vector(3, u8) = .{ row[x], green[x], blue[x] };
        const rgb: @Vector(3, f64) = @floatFromInt(bytes);
        const linear: @Vector(3, f32) = @floatCast(rgb * @as(@Vector(3, f64), @splat(scale)));
        output[x].r = linear[0];
        output[x].g = linear[1];
        output[x].b = linear[2];
    }
}

test "planar RGBE decode preserves guards and exact float bits across tails" {
    var scales: [256]f64 = undefined;
    scales[0] = 0;
    for (1..scales.len) |e| {
        const biased: u64 = e + 887; // (e - 136) + 1023
        scales[e] = @bitCast(biased << 52);
    }
    const sentinel: RgbeTexel = .{ .r = -1, .g = -2, .b = -3, .pdf = -0.0, .threshold = 5, .alias = 0xfedcba98 };
    const exponents = [_]u8{ 0, 1, 136, 255 };
    const expected = [_][3]u32{
        .{ 0, 0, 0 },
        .{ 0x003fc000, 0x00004000, 0x00200000 }, // subnormal
        .{ 0x437f0000, 0x3f800000, 0x43000000 },
        .{ 0x7eff0000, 0x7b000000, 0x7e800000 },
    };
    var row: [4 * 33]u8 = undefined;
    var output: [35]RgbeTexel = undefined;
    for (0..34) |width| {
        for (0..width) |x| {
            row[x] = 255;
            row[width + x] = 1;
            row[2 * width + x] = 128;
            row[3 * width + x] = exponents[(width + x) % exponents.len];
        }
        @memset(&output, sentinel);
        peanut_decode_rgbe_zig(&row, @intCast(width), &scales, output[1..].ptr);
        for (output, 0..) |texel, i| {
            if (@as(u32, @bitCast(texel.pdf)) != 0x80000000 or texel.threshold != sentinel.threshold or
                texel.alias != sentinel.alias) return error.SamplingFieldsChanged;
            if (i == 0 or i > width) {
                if (texel.r != sentinel.r or texel.g != sentinel.g or texel.b != sentinel.b)
                    return error.OutputGuardChanged;
            } else {
                const bits = expected[(width + i - 1) % expected.len];
                if (@as(u32, @bitCast(texel.r)) != bits[0] or @as(u32, @bitCast(texel.g)) != bits[1] or
                    @as(u32, @bitCast(texel.b)) != bits[2]) return error.RadianceMismatch;
            }
        }
    }
}
