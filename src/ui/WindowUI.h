#pragma once

#include <peanut-ui/src/lib.rs.h>

#include <memory>

namespace Peanut
{
class Application;
}

namespace peanut_ui
{
class WindowUI
{
public:
    explicit WindowUI(Peanut::Application& app);
    ~WindowUI();

    WindowUI(const WindowUI&) = delete;
    WindowUI& operator=(const WindowUI&) = delete;

    // Input and Canvas rectangles use framebuffer pixels.
    const Input& Begin();
    Canvas StudioFrame(Studio& model, rust::Vec<Row>& rows, Commands& commands);
    Canvas SphereFrame(Demo& model);
    void Overlay();

private:
    struct State;
    std::unique_ptr<State> m_State;
};
}
