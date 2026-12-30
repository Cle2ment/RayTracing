struct RgbeTexel
{
    float r;
    float g;
    float b;
    float pdf;
    float threshold;
    uint32 alias;
};

export void peanut_decode_rgbe_ispc(const uniform uint8* uniform row, uniform uint32 width,
                                    const uniform double* uniform scales, uniform RgbeTexel* uniform output)
{
    const uniform uint8* uniform green = row + width;
    const uniform uint8* uniform blue = green + width;
    const uniform uint8* uniform exponent = blue + width;

    foreach (x = 0 ... width)
    {
        const double scale = scales[exponent[x]];
        output[x].r = (float)((double)row[x] * scale);
        output[x].g = (float)((double)green[x] * scale);
        output[x].b = (float)((double)blue[x] * scale);
    }
}
