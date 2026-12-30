#pragma once

#include "../rtx/Film.h"

#include <iosfwd>
#include <span>

namespace Peanut::CLI
{
// The caller supplies an empty binary output stream and owns flushing and closing it.
// Input is row-major, top to bottom; an empty AOV span writes beauty only.
void WriteExr(std::ostream& stream, unsigned width, unsigned height, std::span<const rt::Vec3> beauty,
              std::span<const rt::FilmAov> aovs);
}
