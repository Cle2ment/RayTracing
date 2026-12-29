#include "../RayTracing/src/InteropProtocol.h"

#include <iostream>

int main()
{
    using namespace rt::display;
    unsigned state, event;
    Version running, requested;
    while (std::cin >> state >> event >> running.document >> running.revision
                    >> requested.document >> requested.revision)
    {
        const auto next = Next(static_cast<BufferState>(state), static_cast<Event>(event));
        std::cout << static_cast<unsigned>(next) << ' ' << (running == requested) << '\n';
    }
    return std::cin.eof() ? 0 : 1;
}
