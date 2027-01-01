#include "Editor.h"
#include "Display.h"
#include "EditorController.h"
#include "FileDialog.h"
#include "Panels.h"
#include "../project/ProjectFiles.h"

#include <Peanut/Application.h>
#include <Windows.h>
#include <GLFW/glfw3.h>
#include <imgui.h>

#include <chrono>
#include <iostream>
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
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr; // Do not load or overwrite the legacy demo's layout.
        wchar_t windows[MAX_PATH]{};
        const auto length = GetWindowsDirectoryW(windows, MAX_PATH);
        if (length && length < MAX_PATH)
        {
            const auto font = fs::path(windows) / "Fonts" / "msyh.ttc";
            if (fs::is_regular_file(font))
            {
                ImFontConfig config;
                config.MergeMode = true;
                io.Fonts->AddFontFromFileTTF(project::Utf8(font).c_str(), 20.f, &config);
            }
        }
        Style();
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
        m_Panels.texture = nullptr;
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
                std::cout << "window_us=" << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                          << " width=" << m_Panels.model.width << " interop=" << m_UsedInterop << '\n';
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
        try
        {
            m_Controller.BeginFrame();
            const auto actions = Draw(m_Panels);
            if (m_TimingStart != Clock::time_point{} &&
                (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseReleased(ImGuiMouseButton_Right)))
            {
                const auto& io = ImGui::GetIO();
                const auto elapsed = Clock::now() - m_TimingStart;
                std::cout << "pointer_us=" << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                          << " down=" << io.MouseDown[ImGuiMouseButton_Right] << " x=" << io.MousePos.x
                          << " y=" << io.MousePos.y << " yaw=" << m_Panels.model.sampling.yaw
                          << " pitch=" << m_Panels.model.sampling.pitch << '\n';
            }
            m_Controller.Apply(actions);
        }
        catch (const std::exception& error)
        {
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
        m_Panels.texture = result.texture;
        m_UsedInterop = result.interop;
        m_LogFrame = m_TimingStart != Clock::time_point{};
        return {result.interop, std::move(result.warning)};
    }

    Peanut::Application& m_App;
    Clock::time_point m_TimingStart;
    bool m_LogFrame{}, m_Digest{}, m_CloseRequested{}, m_UsedInterop{};
    Display m_Display{EditorController::kWidth, EditorController::kHeight};
    // Destroy the controller (and join its preview worker) before releasing Display's linear slots.
    EditorController m_Controller{*this, m_Display.Targets()};
    PanelState m_Panels{m_Controller.State(), m_Controller.Edits()};
};

std::shared_ptr<Peanut::Layer> AttachEditor(Peanut::Application& app, const std::vector<fs::path>& files,
                                            Editor::Clock::time_point start, bool digest)
{
    auto editor = std::make_shared<Editor>(app, start, digest);
    app.PushLayer(editor);
    if (!files.empty())
        editor->Open(files);
    return editor;
}
}
