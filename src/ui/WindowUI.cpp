#include "WindowUI.h"

#include <Peanut/Application.h>
#include <Peanut/Image.h>

#include <GLFW/glfw3.h>

#include <cmath>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace peanut_ui
{
namespace
{
struct CursorPosition
{
    double x = 0.0, y = 0.0;
    bool operator==(const CursorPosition&) const = default;
};

CursorPosition ReadCursor(GLFWwindow* window)
{
    CursorPosition position;
    glfwGetCursorPos(window, &position.x, &position.y);
    return position;
}

bool IsPaste(int key, int mods)
{
#if defined(__APPLE__)
    return key == GLFW_KEY_V && (mods & GLFW_MOD_SUPER);
#else
    return (key == GLFW_KEY_V && (mods & GLFW_MOD_CONTROL)) ||
           (key == GLFW_KEY_INSERT && (mods & GLFW_MOD_SHIFT) && !(mods & GLFW_MOD_CONTROL));
#endif
}

int ReadModifiers(GLFWwindow* window)
{
    const auto either = [window](int left, int right)
    { return glfwGetKey(window, left) == GLFW_PRESS || glfwGetKey(window, right) == GLFW_PRESS; };
    return (either(GLFW_KEY_LEFT_SHIFT, GLFW_KEY_RIGHT_SHIFT) ? GLFW_MOD_SHIFT : 0) |
           (either(GLFW_KEY_LEFT_CONTROL, GLFW_KEY_RIGHT_CONTROL) ? GLFW_MOD_CONTROL : 0) |
           (either(GLFW_KEY_LEFT_ALT, GLFW_KEY_RIGHT_ALT) ? GLFW_MOD_ALT : 0) |
           (either(GLFW_KEY_LEFT_SUPER, GLFW_KEY_RIGHT_SUPER) ? GLFW_MOD_SUPER : 0);
}

void AppendUtf8(std::string& text, unsigned int codepoint)
{
    if (codepoint == 0 || codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff))
        return;
    char bytes[4];
    unsigned int size;
    if (codepoint < 0x80)
    {
        bytes[0] = static_cast<char>(codepoint);
        size = 1;
    }
    else
    {
        size = codepoint < 0x800 ? 2 : codepoint < 0x10000 ? 3 : 4;
        for (unsigned int i = size - 1; i > 0; --i)
        {
            bytes[i] = static_cast<char>(0x80 | (codepoint & 0x3f));
            codepoint >>= 6;
        }
        bytes[0] = static_cast<char>((size == 2 ? 0xc0 : size == 3 ? 0xe0 : 0xf0) | codepoint);
    }
    text.append(bytes, size);
}
}

struct WindowUI::State
{
    explicit State(Peanut::Application& app) : app(app), window(app.GetWindowHandle()), frontend(create())
    {
        if (!window || !windows.emplace(window, this).second)
            throw std::logic_error("WindowUI requires an unbound GLFW window");

        focused = glfwGetWindowAttrib(window, GLFW_FOCUSED) == GLFW_TRUE;
        eventCursor = ReadCursor(window);
        previousCursor = glfwSetCursorPosCallback(window, OnCursor);
        previousMouse = glfwSetMouseButtonCallback(window, OnMouse);
        previousScroll = glfwSetScrollCallback(window, OnScroll);
        previousKey = glfwSetKeyCallback(window, OnKey);
        previousChar = glfwSetCharCallback(window, OnChar);
        previousFocus = glfwSetWindowFocusCallback(window, OnFocus);
    }

    ~State()
    {
        glfwSetWindowFocusCallback(window, previousFocus);
        glfwSetCharCallback(window, previousChar);
        glfwSetKeyCallback(window, previousKey);
        glfwSetScrollCallback(window, previousScroll);
        glfwSetMouseButtonCallback(window, previousMouse);
        glfwSetCursorPosCallback(window, previousCursor);
        windows.erase(window);
    }

    static State* Find(GLFWwindow* window)
    {
        const auto it = windows.find(window);
        return it != windows.end() ? it->second : nullptr;
    }

    void CancelGesture()
    {
        focusLost = true;
        pending.released |= left;
        pending.right_released |= right;
        pending.pressed = pending.right_pressed = false;
        pending.wheel = 0.f;
        pending.keys.clear();
        paste.clear();
        text.clear();
        left = right = false;
        eventCursor.reset();
        pressCursor.reset();
        cursorValid = false;
    }

    static void OnCursor(GLFWwindow* window, double x, double y)
    {
        if (auto* state = Find(window))
        {
            state->eventCursor = CursorPosition{x, y};
            if (state->previousCursor)
                state->previousCursor(window, x, y);
        }
    }

    void MouseButton(bool primary, int action)
    {
        bool& pressed = primary ? pending.pressed : pending.right_pressed;
        bool& released = primary ? pending.released : pending.right_released;
        bool& held = primary ? left : right;
        if (action == GLFW_RELEASE)
        {
            released |= std::exchange(held, false);
        }
        else if (action == GLFW_PRESS && eventCursor)
        {
            // GLFW's Win32 getter reads live OS state, not the position of this queued press.
            // The frame has one point: distinct presses compete, and the latest point wins.
            if (pressCursor && pressCursor != eventCursor)
            {
                if (std::exchange(pending.pressed, false))
                    left = false;
                if (std::exchange(pending.right_pressed, false))
                    right = false;
            }
            pressCursor = eventCursor;
            pressed = held = true;
        }
    }

    static void OnMouse(GLFWwindow* window, int button, int action, int mods)
    {
        if (auto* state = Find(window))
        {
            if (state->focused && !state->focusLost &&
                (button == GLFW_MOUSE_BUTTON_LEFT || button == GLFW_MOUSE_BUTTON_RIGHT))
                state->MouseButton(button == GLFW_MOUSE_BUTTON_LEFT, action);
            if (state->previousMouse)
                state->previousMouse(window, button, action, mods);
        }
    }

    static void OnScroll(GLFWwindow* window, double x, double y)
    {
        if (auto* state = Find(window))
        {
            if (state->focused && !state->focusLost && std::isfinite(y))
                state->pending.wheel += static_cast<float>(y);
            if (state->previousScroll)
                state->previousScroll(window, x, y);
        }
    }

    static void OnKey(GLFWwindow* window, int key, int scancode, int action, int mods)
    {
        if (auto* state = Find(window))
        {
            if (state->focused && !state->focusLost)
            {
                try
                {
                    state->pending.keys.push_back(KeyEvent{key, mods, action});
                    if ((action == GLFW_PRESS || action == GLFW_REPEAT) && IsPaste(key, mods))
                    {
                        if (const char* clipboard = glfwGetClipboardString(window))
                            state->paste = clipboard;
                        else
                            state->paste.clear();
                    }
                }
                catch (...)
                {
                    state->callbackError = std::current_exception();
                }
            }
            if (state->previousKey)
                state->previousKey(window, key, scancode, action, mods);
        }
    }

    static void OnChar(GLFWwindow* window, unsigned int codepoint)
    {
        if (auto* state = Find(window))
        {
            if (state->focused && !state->focusLost)
            {
                try
                {
                    AppendUtf8(state->text, codepoint);
                }
                catch (...)
                {
                    state->callbackError = std::current_exception();
                }
            }
            if (state->previousChar)
                state->previousChar(window, codepoint);
        }
    }

    static void OnFocus(GLFWwindow* window, int hasFocus)
    {
        if (auto* state = Find(window))
        {
            state->focused = hasFocus == GLFW_TRUE;
            if (!state->focused)
                state->CancelGesture();
            if (state->previousFocus)
                state->previousFocus(window, hasFocus);
        }
    }

    const Input& Begin()
    {
        frameReady = false;
        if (callbackError)
            std::rethrow_exception(std::exchange(callbackError, {}));

        int width = 0, height = 0, windowWidth = 0, windowHeight = 0;
        glfwGetFramebufferSize(window, &width, &height);
        glfwGetWindowSize(window, &windowWidth, &windowHeight);
        if (width <= 0 || height <= 0 || windowWidth <= 0 || windowHeight <= 0 ||
            glfwGetWindowAttrib(window, GLFW_ICONIFIED) == GLFW_TRUE)
        {
            CancelGesture();
            input = {};
            return input;
        }

        input = std::exchange(pending, {});
        input.width = static_cast<uint32_t>(width);
        input.height = static_cast<uint32_t>(height);
        input.time = glfwGetTime();
        // Emit a cancellation frame even if GLFW delivered loss and regain in one poll.
        const bool lost = std::exchange(focusLost, false);
        input.focused = focused && !lost;
        input.left = input.focused && left;
        input.right = input.focused && right;
        input.mods = input.focused ? ReadModifiers(window) : 0;
        if (!text.empty())
            input.text = rust::String(text);
        if (!paste.empty())
            input.paste = rust::String::lossy(paste);
        text.clear();
        paste.clear();

        // Cursor coordinates are in window units. Content scale is UI density, not
        // necessarily the framebuffer-to-window ratio (e.g. on Windows at 175% DPI).
        float dpi = 1.f;
        glfwGetWindowContentScale(window, &dpi, nullptr);
        if (!std::isfinite(dpi) || dpi <= 0.f)
            dpi = 1.f;
        input.scale = dpi;
        const auto ratioX = static_cast<double>(width) / windowWidth;
        const auto ratioY = static_cast<double>(height) / windowHeight;
        const auto anchor = std::exchange(pressCursor, std::nullopt);
        const auto position = anchor ? *anchor : ReadCursor(window);
        if (!eventCursor)
            eventCursor = position;
        input.x = static_cast<float>(position.x * ratioX);
        input.y = static_cast<float>(position.y * ratioY);
        if (input.focused && cursorValid && dpi == lastDpi && ratioX == lastRatioX && ratioY == lastRatioY)
        {
            input.dx = input.x - lastX;
            input.dy = input.y - lastY;
        }
        lastX = input.x;
        lastY = input.y;
        lastDpi = dpi;
        lastRatioX = ratioX;
        lastRatioY = ratioY;
        cursorValid = input.focused;
        return input;
    }

    Canvas Finish(Canvas canvas)
    {
        if (!canvas.clipboard.empty())
            glfwSetClipboardString(window, canvas.clipboard.c_str());
        uploadPending |= canvas.damaged;
        frameReady = true;
        return canvas;
    }

    void Overlay()
    {
        if (!frameReady || input.width == 0 || input.height == 0)
            return;
        const bool newImage = !image || image->GetWidth() != input.width || image->GetHeight() != input.height;
        if (uploadPending || newImage)
        {
            const auto pixels = frontend->pixels();
            if (pixels.size() != static_cast<uint64_t>(input.width) * input.height)
                throw std::runtime_error("CPUI returned an unexpected framebuffer size");
            // Little-endian CPUI pixels are premultiplied BGRA8. DrawImage must blend
            // as ONE / ONE_MINUS_SRC_ALPHA, not multiply the source by alpha again.
            if (newImage)
                image = std::make_unique<Peanut::Image>(input.width, input.height, Peanut::ImageFormat::BGRA);
            image->SetData(pixels.data());
            uploadPending = false;
        }
        app.DrawImage(image->GetDescriptorSet(), 0.f, 0.f, static_cast<float>(input.width),
                      static_cast<float>(input.height));
    }

    Peanut::Application& app;
    GLFWwindow* window;
    rust::Box<Frontend> frontend;
    std::unique_ptr<Peanut::Image> image;
    Input input{};
    Input pending{};
    std::string text, paste;
    std::exception_ptr callbackError;
    bool focused = false, focusLost = false, left = false, right = false;
    bool cursorValid = false, frameReady = false, uploadPending = false;
    std::optional<CursorPosition> eventCursor, pressCursor;
    float lastX = 0.f, lastY = 0.f, lastDpi = 1.f;
    double lastRatioX = 1.0, lastRatioY = 1.0;

    GLFWcursorposfun previousCursor = nullptr;
    GLFWmousebuttonfun previousMouse = nullptr;
    GLFWscrollfun previousScroll = nullptr;
    GLFWkeyfun previousKey = nullptr;
    GLFWcharfun previousChar = nullptr;
    GLFWwindowfocusfun previousFocus = nullptr;
    // GLFW dispatch and WindowUI lifetime are both on the application thread.
    static inline std::unordered_map<GLFWwindow*, State*> windows;
};

WindowUI::WindowUI(Peanut::Application& app) : m_State(std::make_unique<State>(app))
{
}
WindowUI::~WindowUI() = default;

const Input& WindowUI::Begin()
{
    return m_State->Begin();
}

Canvas WindowUI::StudioFrame(Studio& model, rust::Vec<Row>& rows, Commands& commands)
{
    return m_State->Finish(m_State->frontend->studio(m_State->input, model, rows, commands));
}

Canvas WindowUI::SphereFrame(Demo& model)
{
    return m_State->Finish(m_State->frontend->spheres(m_State->input, model));
}

void WindowUI::Overlay()
{
    m_State->Overlay();
}
}
