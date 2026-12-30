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
        output[x].r = @floatCast(@as(f64, @floatFromInt(row[x])) * scale);
        output[x].g = @floatCast(@as(f64, @floatFromInt(green[x])) * scale);
        output[x].b = @floatCast(@as(f64, @floatFromInt(blue[x])) * scale);
    }
}
