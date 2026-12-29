#include "../RayTracing/optix/PixelIndex.h"

#include <iostream>

int main()
{
    unsigned w, h, x, y;
    unsigned long long count;
    while (std::cin >> w >> h >> count >> x >> y)
    {
        if (!rt::ValidLaunch(w, h, count) || x >= w || y >= h)
        {
            std::cout << "invalid invalid\n";
            continue;
        }

        // Negative control: use the height instead of the width as the row stride.
        std::cout << rt::PixelIndex(x, y, w) << ' ' << rt::PixelIndex(x, y, h) << '\n';
    }
    return std::cin.eof() && std::cout.flush() ? 0 : 1;
}
