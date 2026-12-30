#include "../src/rtx/Bsdf.h"
#include "../src/rtx/Transport.h"

#include <iomanip>
#include <iostream>
#include <initializer_list>

int main()
{
    using rt::path::Power;
    using rt::path::Spectrum;
    std::cout << std::setprecision(17);
    unsigned a, b, p, q, f, m;
    while (std::cin >> a >> b >> p >> q >> f >> m)
    {
        if ((!a && !b) || !p || p > q || f > q || m > q)
        {
            std::cout << "invalid\n";
            continue;
        }
        const double survival = double(p) / q;
        const auto compensated = Spectrum{double(a), 0, 0}.Compensate(survival);
        const float f0 = float(f) / float(q);
        const auto fresnel = rt::bsdf::detail::Fresnel({f0, f0, f0}, float(m) / float(q));
        Spectrum sum{};
        sum.Accumulate({double(a), 0, 0});
        sum.Accumulate({double(b), 0, 0});
        const auto pair = sum.Mean(2);
        for (unsigned sample : {p, q, f, m})
            sum.Accumulate({double(sample), 0, 0});
        std::cout << Power(a, b) << ' ' << Power(b, a) << ' ' << compensated.x << ' ' << fresnel.x << ' '
                  << sum.Mean(6).x << ' ' << pair.x << '\n';
    }
    return std::cin.eof() ? 0 : 1;
}
