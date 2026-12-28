#include "../RayTracing/src/InteropProtocol.h"

#include <iostream>

int main()
{
    using namespace rt::display;
    unsigned phase, event;
    Version running, requested;
    while (std::cin >> phase >> event >> running.document >> running.revision
                    >> requested.document >> requested.revision)
    {
        const auto next = Next(static_cast<Phase>(phase), static_cast<Event>(event));
        std::cout << static_cast<unsigned>(next) << ' ' << (running == requested) << '\n';
    }
    return std::cin.eof() ? 0 : 1;
}
