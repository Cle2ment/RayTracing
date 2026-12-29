#include "FileDialog.h"
#include "Panels.h"
#include "Preview.h"
#include "Display.h"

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

static std::string Utf8(const fs::path& file)
{
    const auto text = file.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

class Editor final : public Peanut::Layer
{
public:
    using Clock = std::chrono::steady_clock;

    explicit Editor(Clock::time_point start) : m_TimingStart(start) {}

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
                io.Fonts->AddFontFromFileTTF(Utf8(font).c_str(), 20.f, &config);
            }
        }
        Style();
        auto* window = Peanut::Application::Get().GetWindowHandle();
        glfwSetWindowSizeLimits(window, 720, 500, GLFW_DONT_CARE, GLFW_DONT_CARE);
        glfwSetWindowUserPointer(window, this);
        glfwSetDropCallback(window, [](GLFWwindow* handle, int count, const char** paths) {
            auto& editor = *static_cast<Editor*>(glfwGetWindowUserPointer(handle));
            try
            {
                std::vector<fs::path> files;
                for (int i = 0; i < count; ++i)
                    files.emplace_back(reinterpret_cast<const char8_t*>(paths[i]));
                editor.Open(files);
            }
            catch (const std::exception& error)
            {
                editor.Fail(error);
            }
        });
        m_UI.environmentName = "Neutral";
    }

    void OnDetach() override
    {
        auto* window = Peanut::Application::Get().GetWindowHandle();
        glfwSetDropCallback(window, nullptr);
        glfwSetWindowUserPointer(window, nullptr);
        m_UI.texture = nullptr;
    }

    void Open(const std::vector<fs::path>& files)
    {
        fs::path scene, sky;
        for (const auto& path : files)
        {
            const bool hdr = _wcsicmp(path.extension().c_str(), L".hdr") == 0;
            auto& destination = hdr ? sky : scene;
            if (!destination.empty())
                throw std::invalid_argument("Open one scene and one HDR environment at a time.");
            destination = path;
        }
        m_Preview.Load(std::move(scene), std::move(sky));
        m_UI.error.clear();
    }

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
                          << " width=" << m_UI.width << " interop=" << m_UsedInterop << '\n';
                m_LogFrame = false;
            }
            if (!m_Preview.Busy())
                return;
            PreviewSettings settings;
            settings.render = {kWidth, kHeight, static_cast<unsigned>(m_UI.samples), 42,
                static_cast<unsigned>(m_UI.bounces), 64, m_UI.camera, m_UI.intensity, m_UI.rotation, true};
            settings.targets = m_Display.Targets();
            settings.yaw = m_UI.yaw;
            settings.pitch = m_UI.pitch;
            settings.zoom = m_UI.zoom;
            if (!m_Preview.Update(settings, [this](const rt::Frame& frame, unsigned width, unsigned height) {
                Present(frame, width, height);
            }))
                return;
            if (m_UI.document != m_Preview.Identity())
            {
                m_UI.document = m_Preview.Identity();
                m_UI.camera = 0;
                m_UI.pitch = m_UI.yaw = 0;
                m_UI.zoom = 1;
                m_UI.scene = m_Preview.Document();
                m_UI.sceneName = Utf8(m_Preview.SceneFile().filename());
            }
            if (!m_Preview.SkyFile().empty())
                m_UI.environmentName = Utf8(m_Preview.SkyFile().filename());
            if (m_UI.scene)
            {
                if (m_Preview.Interactive())
                    return;
                std::cout << "Presented document " << m_UI.document << ": " << m_UI.sceneName
                          << ", instances=" << m_UI.scene->instances.size() << ", spp=" << m_UI.samples
                          << ", camera=" << m_UI.camera << ", sky=" << m_UI.environmentName << std::endl;
            }
        }
        catch (const std::exception& error)
        {
            Fail(error);
        }
    }

    void OnUIRender() override
    {
        m_UI.busy = m_Preview.Busy();
        m_UI.pickable = m_UI.texture && m_Preview.Pickable();
        m_UI.status = m_Preview.Interactive() ? "Interactive preview  /  1 spp"
            : m_UI.busy ? "Updating preview..."
            : !m_UI.scene ? "Drop a scene or open a file"
            : !m_UI.texture ? "Preview unavailable"
            : m_UsedInterop ? "Preview ready  /  CUDA-Vulkan" : "Preview ready  /  GPU readback";
        try
        {
            const auto actions = Draw(m_UI);
            if (m_TimingStart != Clock::time_point{} && (ImGui::IsMouseClicked(ImGuiMouseButton_Right)
                || ImGui::IsMouseReleased(ImGuiMouseButton_Right)))
            {
                const auto& io = ImGui::GetIO();
                const auto elapsed = Clock::now() - m_TimingStart;
                std::cout << "pointer_us=" << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                          << " down=" << io.MouseDown[ImGuiMouseButton_Right] << " x=" << io.MousePos.x
                          << " y=" << io.MousePos.y << " yaw=" << m_UI.yaw << " pitch=" << m_UI.pitch << '\n';
            }
            if (actions.dismiss)
                m_UI.error.clear();
            if (actions.pickX >= 0 && actions.pickY >= 0 && m_UI.pickable)
            {
                const auto id = m_Preview.Pick(static_cast<unsigned>(actions.pickX),
                                               static_cast<unsigned>(actions.pickY));
                m_UI.scene->Select(id);
            }
            if (actions.display && m_Preview.Frame().deviceOutput)
                Present(m_Preview.Frame(), m_Preview.Width(), m_Preview.Height());
            if (actions.render && m_UI.scene)
            {
                m_UI.error.clear();
                if (actions.motion)
                    m_Preview.Motion(actions.sceneChanged);
                else
                    m_Preview.Request(actions.sceneChanged);
            }
            if (m_Preview.Interactive() && (ImGui::IsMouseReleased(ImGuiMouseButton_Right)
                || ImGui::IsMouseReleased(ImGuiMouseButton_Left)))
                m_Preview.Request(false);
            if (actions.openScene || actions.openEnvironment)
            {
                const auto file = ChooseFile(actions.openEnvironment ? FileDialog::Environment : FileDialog::Source);
                if (!file.empty())
                    Open({file});
            }
        }
        catch (const std::exception& error)
        {
            Fail(error);
        }
    }

private:
    static constexpr unsigned kWidth = 800, kHeight = 600;

    void Present(const rt::Frame& frame, unsigned width, unsigned height)
    {
        const auto presented = m_Display.Present(frame, width, height, m_UI.exposure, m_UI.denoise, m_UI.interop);
        m_UI.width = width;
        m_UI.height = height;
        m_UI.texture = presented.texture;
        m_UsedInterop = presented.interop;
        m_LogFrame = m_TimingStart != Clock::time_point{};
        if (!presented.warning.empty())
        {
            m_UI.interop = false;
            m_UI.error = presented.warning;
        }
    }

    void Fail(const std::exception& error)
    {
        m_UI.error = error.what();
        std::cerr << "Editor: " << error.what() << '\n';
    }

    Clock::time_point m_TimingStart;
    bool m_LogFrame{};
    PanelState m_UI;
    Display m_Display{kWidth, kHeight};
    Preview m_Preview; // Joins the worker before Display releases the linear slots.
    bool m_UsedInterop{};
};
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        const bool timings = argc > 1 && std::wstring_view(argv[1]) == L"--timings";
        const auto start = timings ? studio::Editor::Clock::now() : studio::Editor::Clock::time_point{};
        Peanut::Application app({"Peanut Studio", 1440, 860});
        auto editor = std::make_shared<studio::Editor>(start);
        app.PushLayer(editor);
        const int first = timings ? 2 : 1;
        if (argc > first)
            editor->Open(std::vector<std::filesystem::path>(argv + first, argv + argc));
        app.Run();
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "peanut-editor: " << error.what() << '\n';
        return 1;
    }
}
