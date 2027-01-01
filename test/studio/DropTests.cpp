#include "DropTests.h"
#include "../../src/editor/Editor.h"

#include <Peanut/Application.h>
#include <WindowUI.h>
#include <Windows.h>
#include <ShlObj.h>
#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#ifndef GLFW_EXPOSE_NATIVE_WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#endif
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>

namespace studio::test
{
namespace
{
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

void Check(bool ok, const char* message)
{
    if (!ok)
        throw std::runtime_error(message);
}

[[noreturn]] void Win32Error(const char* call)
{
    const auto error = static_cast<int>(GetLastError());
    throw std::system_error(error, std::system_category(), call);
}

std::string Utf8Filename(const fs::path& file)
{
    const auto utf8 = file.filename().u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

// Drive the registered callbacks without moving the user's pointer. A press
// and a later move can arrive in a single event poll, even across panels.
void CheckPressPosition(Peanut::Application& app)
{
    auto* window = app.GetWindowHandle();
    peanut_ui::WindowUI ui(app);
    const auto focus = glfwSetWindowFocusCallback(window, nullptr);
    const auto cursor = glfwSetCursorPosCallback(window, nullptr);
    const auto mouse = glfwSetMouseButtonCallback(window, nullptr);
    Check(focus && cursor && mouse, "Missing CPUI input callbacks");
    focus(window, GLFW_TRUE);

    int width{}, height{};
    glfwGetWindowSize(window, &width, &height);
    Check(width > 0 && height > 0, "Empty window in press test");
    for (int button : {GLFW_MOUSE_BUTTON_LEFT, GLFW_MOUSE_BUTTON_RIGHT})
    {
        cursor(window, width * 0.75, height * 0.25);
        mouse(window, button, GLFW_PRESS, 0);
        cursor(window, width * 0.25, height * 0.75);
        const auto& press = ui.Begin();
        Check((button == GLFW_MOUSE_BUTTON_LEFT ? press.pressed : press.right_pressed) &&
                  press.x == press.width * 0.75f && press.y == press.height * 0.25f,
              "CPUI press followed a later cursor event");
        mouse(window, button, GLFW_RELEASE, 0);
        const auto& release = ui.Begin();
        Check(button == GLFW_MOUSE_BUTTON_LEFT ? release.released : release.right_released, "Lost CPUI button release");
    }
    std::cout << "cpui_press_position=passed\n";
}

// Exercise the real window loop after the drop has published both the document
// and its GPU image. Include a resize while the old overlay can still be in use.
void DrawDroppedScene(Peanut::Application& app)
{
    struct Resize final : Peanut::Layer
    {
        void OnUpdate(float) override
        {
            auto& app = Peanut::Application::Get();
            if (frames == 2)
                glfwSetWindowSize(app.GetWindowHandle(), 1024, 700);
            if (frames >= 5)
                app.Close();
        }

        void OnUIRender() override
        {
            int width{}, height{};
            glfwGetFramebufferSize(Peanut::Application::Get().GetWindowHandle(), &width, &height);
            Check(width > 0 && height > 0, "Empty CPUI framebuffer after drop");
            if (!frames)
                firstWidth = width;
            resized |= width != firstWidth;
            ++frames;
        }

        int frames{}, firstWidth{};
        bool resized{};
    };
    auto probe = std::make_shared<Resize>();
    app.PushLayer(probe);
    app.Run();
    Check(probe->frames >= 5 && probe->resized, "CPUI window did not render through a resize");
    std::cout << "cpui_frames=" << probe->frames << " resize=passed\n";
}

void SendDrop(HWND window, const std::wstring& names)
{
    Check(names.size() <= ((std::numeric_limits<SIZE_T>::max)() - sizeof(DROPFILES)) / sizeof(wchar_t),
          "Drop path list is too large");
    DROPFILES header{};
    header.pFiles = static_cast<DWORD>(sizeof(header));
    header.fWide = TRUE;
    const auto bytes = names.size() * sizeof(wchar_t);
    std::unique_ptr<std::remove_pointer_t<HGLOBAL>, decltype(&GlobalFree)> handle(
        GlobalAlloc(GMEM_MOVEABLE, sizeof(header) + bytes), &GlobalFree);
    if (!handle)
        Win32Error("GlobalAlloc for WM_DROPFILES");
    auto* data = static_cast<unsigned char*>(GlobalLock(handle.get()));
    if (!data)
        Win32Error("GlobalLock for WM_DROPFILES");
    std::memcpy(data, &header, sizeof(header));
    std::memcpy(data + sizeof(header), names.data(), bytes);
    SetLastError(ERROR_SUCCESS);
    if (!GlobalUnlock(handle.get()) && GetLastError() != ERROR_SUCCESS)
        Win32Error("GlobalUnlock for WM_DROPFILES");
    // GLFW consumes the handle with DragFinish before the synchronous send returns.
    Check(SendMessageW(window, WM_DROPFILES, reinterpret_cast<WPARAM>(handle.release()), 0) == 0,
          "Unexpected result from GLFW WM_DROPFILES");
}

class Capture
{
public:
    explicit Capture(std::streambuf* buffer) : m_Previous(std::cout.rdbuf(buffer)) {}
    ~Capture() { std::cout.rdbuf(m_Previous); }
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

private:
    std::streambuf* m_Previous;
};
}

void CheckDrop(Peanut::Application& app, std::span<const fs::path> files, std::string_view expectedDigest)
{
    const auto deadline = Clock::now() + 90s;
    Check(expectedDigest.size() == 64 &&
              std::ranges::all_of(expectedDigest,
                                  [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }),
          "Expected a lowercase 64-character linear digest");
    Check(files.size() == 1 || files.size() == 2, "Expected a .peanut project or a .glb and .hdr batch");
    std::wstring names;
    std::string sky;
    unsigned models = 0;
    bool unicodePathWithSpace = false;
    for (const auto& input : files)
    {
        Check(!input.empty() && input.native().find(L'\0') == std::wstring::npos, "Invalid drop path");
        const auto ext = input.extension();
        if (files.size() == 1)
            Check(_wcsicmp(ext.c_str(), L".peanut") == 0, "Single drop input must be a .peanut project");
        else if (_wcsicmp(ext.c_str(), L".hdr") == 0)
            sky = Utf8Filename(input);
        else
        {
            Check(_wcsicmp(ext.c_str(), L".glb") == 0, "Batch drop only accepts .glb and .hdr");
            ++models;
        }
        const auto absolute = fs::absolute(input);
        Check(fs::is_regular_file(absolute), "Drop fixture is not a regular file");
        const auto& native = absolute.native();
        unicodePathWithSpace |= native.find(L' ') != std::wstring::npos &&
                                std::ranges::any_of(native, [](wchar_t c) { return c > L'\x7f'; });
        names.append(native);
        names.push_back(L'\0');
    }
    Check(files.size() == 1 || (models == 1 && !sky.empty()), "Batch drop requires one .glb and one .hdr");
    Check(files.size() == 1 || unicodePathWithSpace, "Batch fixture must exercise a Unicode path with spaces");
    names.push_back(L'\0');

    auto* glfwWindow = app.GetWindowHandle();
    Check(glfwWindow != nullptr, "Drop test requires the application's GLFW window");
    const auto window = glfwGetWin32Window(glfwWindow);
    Check(window != nullptr, "Cannot get the application's native GLFW window");
    DWORD process = 0;
    const auto thread = GetWindowThreadProcessId(window, &process);
    if (!thread)
        Win32Error("GetWindowThreadProcessId");
    Check(process == GetCurrentProcessId() && thread == GetCurrentThreadId(),
          "Drop must target the application's window on its owning thread");
    glfwHideWindow(glfwWindow);
    Check(!IsWindowVisible(window), "Drop test window is still visible");
    CheckPressPosition(app);
    auto& layer = AttachEditor(app, {}, {}, true);

    Check(Clock::now() < deadline, "Timed out preparing the drop test");
    SendDrop(window, names);
    // Dispatch has returned and GLFW has freed its paths; the editor now has to use its own copy.
    bool digestSeen = false;
    constexpr std::string_view digestPrefix = "linear_rgb32_sha256=";
    while (Clock::now() < deadline)
    {
        std::ostringstream output;
        {
            // Only the main-thread Editor writes these C++ stdout lines; the render worker uses C stderr.
            Capture capture(output.rdbuf());
            layer.OnUpdate(0.f);
        }
        Check(Clock::now() < deadline, "Timed out waiting for dropped files to present");
        const auto text = output.str();
        if (!text.empty())
            std::cout << text << std::flush;
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);)
        {
            const std::string_view entry = line;
            if (entry.starts_with(digestPrefix))
            {
                Check(entry.substr(digestPrefix.size()) == expectedDigest, "Dropped scene linear digest differs");
                digestSeen = true;
            }
            else if (entry.starts_with("Presented document "))
            {
                Check(digestSeen, "Dropped document was presented without its linear digest");
                Check(sky.empty() || entry.ends_with(", sky=" + sky), "Drop did not load the requested HDR");
                DrawDroppedScene(app);
                return;
            }
        }
        std::this_thread::sleep_for(5ms);
    }
    throw std::runtime_error("Timed out waiting for dropped files to present");
}
}
