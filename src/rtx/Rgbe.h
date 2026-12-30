#pragma once

#include "Environment.h"

namespace rt::detail
{
// One validated RLE scanline: four byte planes, each width bytes.
// Only radiance is written; the sampling table is built after all rows.
void DecodeRgbeRow(const unsigned char* row, unsigned width, EnvironmentTexel* output);
}
