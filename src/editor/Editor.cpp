#include "Editor.h"
#include "Display.h"
#include "EditorController.h"
#include "FileDialog.h"
#include "Panels.h"
#include "../project/ProjectFiles.h"

#include <Peanut/Application.h>
#include <Windows.h>
#include <GLFW/glfw3.h>

#include <chrono>
#include <iostream>
#include <memory>
#include <string_view>
#include <stdexcept>
#include <utility>

namespace studio
{
namespace fs = std::filesystem;

class Editor final : public Peanut::Layer, private EditorHost
{
public:
    using Clock = std::chrono::steady_clock;

    Editor(Peanut::Application& app, Clock::time_point start, bool digest)
        : m_App(app), m_TimingStart(start), m_Digest(digest)
    {
    }

    void OnAttach() override
    {
        auto* window = m_App.GetWindowHandle();
        glfwSetWindowSizeLimits(window, 720, 500, GLFW_DONT_CARE, GLFW_DONT_CARE);
        glfwSetWindowUserPointer(window, this);
        glfwSetWindowCloseCallback(window,
                                   [](GLFWwindow* handle)
                                   {
                                       glfwSetWindowShouldClose(handle, GLFW_FALSE);
                                       static_cast<Editor*>(glfwGetWindowUserPointer(handle))->m_CloseRequested = true;
                                   });
        glfwSetDropCallback(window,
                            [](GLFWwindow* handle, int count, const char** paths)
                            {
                                auto& editor = *static_cast<Editor*>(glfwGetWindowUserPointer(handle));
                                try
                                {
                                    std::vector<fs::path> files;
                                    for (int i = 0; i < count; ++i)
                                        files.emplace_back(reinterpret_cast<const char8_t*>(paths[i]));
                                    editor.m_Controller.Drop(std::move(files));
                                }
                                catch (const std::exception& error)
                                {
                                    editor.m_Controller.Fail(error);
                                }
                            });
    }

    void OnDetach() override
    {
        auto* window = m_App.GetWindowHandle();
        glfwSetDropCallback(window, nullptr);
        glfwSetWindowCloseCallback(window, nullptr);
        glfwSetWindowUserPointer(window, nullptr);
        m_Texture = nullptr;
    }

    void Open(const std::vector<fs::path>& files) { m_Controller.Open(files); }

    void OnUpdate(float) override
    {
        try
        {
            // OnUpdate runs after the previous GUI iteration submitted its swapchain image.
            // This measures application delivery, not physical scan-out.
            if (m_LogFrame)
            {
                const auto elapsed = Clock::now() - m_TimingStart;
                const auto& state = m_Controller.State();
                std::cout << "window_us=" << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                          << " width=" << state.width << " interop=" << m_UsedInterop << " height=" << state.height
                          << " fast=" << m_Fast
                          << " trace_resident_bytes=" << m_Controller.Metrics().deviceMemory.ResidentBytes()
                          << " film_slots_bytes=" << 2 * m_Display.Targets().capacity * sizeof(rt::Vec3) << '\n';
                m_LogFrame = false;
            }
            if (std::exchange(m_CloseRequested, false) && m_Controller.ConfirmReplacement())
            {
                m_App.Close();
                return;
            }
            m_Controller.Update();
        }
        catch (const std::exception& error)
        {
            m_Controller.Fail(error);
        }
    }

    void OnUIRender() override
    {
        // A failed UI or compositor cannot display its own error. Let the application
        // report it rather than retrying a poisoned frontend every frame.
        m_Controller.BeginFrame();
        const auto& input = m_Panels.Begin();
        auto& state = m_Controller.State();
        const auto actions = m_Panels.Draw(state, m_Controller.Edits(), m_Texture, input);
        if (m_TimingStart != Clock::time_point{} && (input.right_pressed || input.right_released))
        {
            const auto elapsed = Clock::now() - m_TimingStart;
            std::cout << "pointer_us=" << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                      << " down=" << input.right << " x=" << input.x << " y=" << input.y
                      << " yaw=" << state.sampling.yaw << " pitch=" << state.sampling.pitch << '\n';
        }
        try
        {
            m_Controller.Apply(actions);
        }
        catch (const std::exception& error)
        {
            m_Controller.Edits().EndGesture();
            m_Controller.Fail(error);
        }
    }

private:
    fs::path Choose(FileDialog mode) override { return ChooseFile(mode); }

    DocumentSession::ReplacementChoice AskReplacement() override
    {
        using Choice = DocumentSession::ReplacementChoice;
        const auto choice =
            MessageBoxW(GetActiveWindow(),
                        L"Save changes to the current project?\nChoose No to discard them, or Cancel to keep editing.",
                        L"Peanut Studio", MB_ICONWARNING | MB_YESNOCANCEL | MB_DEFBUTTON3);
        return choice == IDYES ? Choice::Save : choice == IDNO ? Choice::Discard : Choice::Cancel;
    }

    ResourceChoice AskResource(const fs::path& file, bool changed) override
    {
        const std::wstring prompt =
            (changed ? L"An asset has changed:\n" : L"An asset or one of its dependencies cannot be read:\n") +
            file.native() +
            (changed ? L"\n\nYes: reimport these bytes. No: locate another source. Cancel: keep the current scene."
                     : L"\n\nLocate the source file and its dependencies?");
        const auto choice =
            MessageBoxW(GetActiveWindow(), prompt.c_str(), L"Peanut Studio — Project resources",
                        MB_ICONWARNING | (changed ? MB_YESNOCANCEL | MB_DEFBUTTON3 : MB_YESNO | MB_DEFBUTTON2));
        if (changed && choice == IDYES)
            return ResourceChoice::Reimport;
        if (choice == (changed ? IDNO : IDYES))
            return ResourceChoice::Locate;
        return ResourceChoice::Cancel;
    }

    void InspectFrame(const rt::Frame& frame) override
    {
        if (!m_Digest)
            return;
        const auto digest = project::Hash(m_Display.ReadLinearBytes(frame));
        constexpr std::string_view hex = "0123456789abcdef";
        std::string text;
        for (auto byte : digest)
        {
            text += hex[byte >> 4];
            text += hex[byte & 15];
        }
        std::cout << "linear_rgb32_sha256=" << text << std::endl;
    }

    Presented Present(const rt::Frame& frame, unsigned width, unsigned height, float exposure, bool denoise,
                      bool interop) override
    {
        auto result = m_Display.Present(frame, width, height, exposure, denoise, interop);
        if (!result.texture)
            throw std::runtime_error("Display did not return a preview texture");
        m_Texture = result.texture;
        m_UsedInterop = result.interop;
        m_Fast = frame.layers.empty();
        m_LogFrame = m_TimingStart != Clock::time_point{};
        return {result.interop, std::move(result.warning)};
    }

    Peanut::Application& m_App;
    Clock::time_point m_TimingStart;
    bool m_LogFrame{}, m_Digest{}, m_CloseRequested{}, m_UsedInterop{}, m_Fast{};
    Display m_Display{1280 * 720}; // Pixel budget per linear slot, independent of aspect and window size.
    // Destroy the controller (and join its preview worker) before releasing Display's linear slots.
    EditorController m_Controller{*this, m_Display.Targets()};
    Panels m_Panels{m_App};
    void* m_Texture{};
};

Peanut::Layer& AttachEditor(Peanut::Application& app, const std::vector<fs::path>& files,
                            Editor::Clock::time_point start, bool digest)
{
    auto editor = std::make_shared<Editor>(app, start, digest);
    app.PushLayer(editor);
    if (!files.empty())
        editor->Open(files);
    return *editor;
}
}
