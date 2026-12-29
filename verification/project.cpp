#include "../RayTracing/editor/ProjectProtocol.h"

#include <iostream>
#include <vector>

namespace
{
    using studio::project::Identity;

    bool Read(Identity& x)
    {
        return bool(std::cin >> x.id >> x.source >> x.parent);
    }
}

int main()
{
    using namespace studio::project;
    char mode;
    while (std::cin >> mode)
    {
        if (mode == 'a')
        {
            std::uint32_t version;
            unsigned resourcesMatch;
            std::size_t ni, ns;
            if (!(std::cin >> version >> resourcesMatch >> ni >> ns) || resourcesMatch > 1)
                return 1;
            std::vector<Identity> imported(ni), saved(ns);
            for (auto& x : imported)
                if (!Read(x))
                    return 1;
            for (auto& x : saved)
                if (!Read(x))
                    return 1;
            std::cout << Accept(version, imported, saved, resourcesMatch == 1) << '\n';
        }
        else if (mode == 'e')
        {
            Identity x;
            if (!Read(x))
                return 1;
            const auto bytes = Encode(x);
            for (std::size_t i = 0; i < bytes.size(); ++i)
                std::cout << (i != 0 ? " " : "") << unsigned(bytes[i]);
            std::cout << '\n';
        }
        else if (mode == 'd')
        {
            std::array<std::uint8_t, 24> bytes{};
            for (auto& byte : bytes)
            {
                unsigned value;
                if (!(std::cin >> value) || value > 255)
                    return 1;
                byte = static_cast<std::uint8_t>(value);
            }
            const auto x = Decode(bytes);
            std::cout << x.id << ' ' << x.source << ' ' << x.parent << '\n';
        }
        else
            return 1;
    }
    return std::cin.eof() ? 0 : 1;
}
