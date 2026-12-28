#include "Import.h"
#include "Panels.h"
#include "Preview.h"
#include "../tools/ImageOutput.h"

#include <Peanut/Application.h>
#include <Peanut/Image.h>
#include <Windows.h>
#include <GLFW/glfw3.h>
#include <imgui.h>

#include <array>
#include <cmath>
#include <iostream>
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
        m_Images = {};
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
            if (!m_Preview.Busy())
                return;
            PreviewSettings settings;
            settings.render = {kWidth, kHeight, static_cast<unsigned>(m_UI.samples), 42,
                static_cast<unsigned>(m_UI.bounces), 64, m_UI.camera, m_UI.intensity, m_UI.rotation, true};
            settings.yaw = m_UI.yaw;
            settings.pitch = m_UI.pitch;
            settings.zoom = m_UI.zoom;
            if (!m_Preview.Update(settings))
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
                m_UI.width = m_Preview.Width();
                m_UI.height = m_Preview.Height();
                Present();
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
        m_UI.pickable = m_Preview.Pickable();
        m_UI.status = m_Preview.Interactive() ? "Interactive preview  /  1 spp"
            : m_UI.busy ? "Updating preview..."
            : (m_UI.scene ? "Preview ready  /  GPU readback" : "Drop a scene or open a file");
        try
        {
            const auto actions = Draw(m_UI);
            if (actions.dismiss)
                m_UI.error.clear();
            if (actions.pickX >= 0 && actions.pickY >= 0 && m_UI.pickable)
            {
                const auto id = m_Preview.Pick(static_cast<unsigned>(actions.pickX),
                                               static_cast<unsigned>(actions.pickY));
                m_UI.scene->Select(id);
            }
            if (actions.display && m_UI.texture)
                Present();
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
                const auto file = ChooseFile(actions.openEnvironment);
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

    void Present()
    {
        const auto& linear = m_Preview.Frame().beauty;
        const double gain = std::exp2(static_cast<double>(m_UI.exposure));
        m_Pixels.resize(linear.size());
        for (size_t i = 0; i < linear.size(); ++i)
        {
            const auto rgb = Peanut::CLI::PreviewColor(linear[i], gain);
            m_Pixels[i] = {rgb[0], rgb[1], rgb[2], 255};
        }
        // Keep both display textures alive across drag/release transitions.
        auto& image = m_Images[m_UI.width == kWidth ? 0 : 1];
        if (!image)
            image = std::make_unique<Peanut::Image>(m_UI.width, m_UI.height, Peanut::ImageFormat::RGBA);
        image->SetData(m_Pixels.data());
        m_UI.texture = image->GetDescriptorSet();
    }

    void Fail(const std::exception& error)
    {
        m_UI.error = error.what();
        std::cerr << "Editor: " << error.what() << '\n';
    }

    PanelState m_UI;
    Preview m_Preview;
    std::array<std::unique_ptr<Peanut::Image>, 2> m_Images;
    std::vector<std::array<unsigned char, 4>> m_Pixels;
};
}

int wmain(int argc, wchar_t** argv)
{
    try
    {
        Peanut::Application app({"Peanut Studio", 1440, 860});
        auto editor = std::make_shared<studio::Editor>();
        app.PushLayer(editor);
        if (argc > 1)
            editor->Open(std::vector<std::filesystem::path>(argv + 1, argv + argc));
        app.Run();
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "peanut-editor: " << error.what() << '\n';
        return 1;
    }
}
