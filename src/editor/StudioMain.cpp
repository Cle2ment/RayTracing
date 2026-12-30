#include "Editor.h"
#include <Peanut/Application.h>

#include <iostream>
#include <string_view>

int wmain(int argc, wchar_t** argv)
{
    try
    {
        int first = 1;
        bool timings = false, digest = false;
        for (; first < argc; ++first)
        {
            const std::wstring_view option = argv[first];
            if (option == L"--timings")
                timings = true;
            else if (option == L"--linear-digest")
                digest = true;
            else
                break;
        }
        using Clock = std::chrono::steady_clock;
        const auto start = timings ? Clock::now() : Clock::time_point{};
        Peanut::Application app({"Peanut Studio", 1440, 860});
        studio::AttachEditor(app, {argv + first, argv + argc}, start, digest);
        app.Run();
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "peanut-editor: " << error.what() << '\n';
        return 1;
    }
}
