const RgbeTexel = extern struct {
    r: f32,
    g: f32,
    b: f32,
    pdf: f32,
    threshold: f32,
    alias: u32,
};

comptime {
    if (@sizeOf(RgbeTexel) != 24 or @alignOf(RgbeTexel) != 4)
        @compileError("Unexpected RGBE texel layout");
}

export fn peanut_decode_rgbe_zig(
    row: [*]const u8,
    width: u32,
    scales: [*]const f64,
    output: [*]RgbeTexel,
) void {
    const stride: usize = width;
    const green = row + stride;
    const blue = green + stride;
    const exponent = blue + stride;

    for (0..stride) |x| {
        const scale = scales[exponent[x]];
        const bytes: @Vector(3, u8) = .{ row[x], green[x], blue[x] };
        const rgb: @Vector(3, f64) = @floatFromInt(bytes);
        const linear: @Vector(3, f32) = @floatCast(rgb * @as(@Vector(3, f64), @splat(scale)));
        output[x].r = linear[0];
        output[x].g = linear[1];
        output[x].b = linear[2];
    }
}
