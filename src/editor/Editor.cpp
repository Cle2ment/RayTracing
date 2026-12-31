#include "Editor.h"
#include "Display.h"
#include "DocumentSession.h"
#include "FileDialog.h"
#include "Panels.h"
#include "Preview.h"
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

static std::string Utf8(const fs::path& file)
{
    const auto text = file.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

class Editor final : public Peanut::Layer
{
public:
    using Clock = std::chrono::steady_clock;

    Editor(Clock::time_point start, bool digest) : m_TimingStart(start), m_Digest(digest) {}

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
        m_UI.history = &m_DocumentSession.Edits();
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
                                    editor.m_Dropped = std::move(files);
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
        glfwSetWindowCloseCallback(window, nullptr);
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
        if (m_Preview.Loading() || m_DocumentSession.Saving())
            throw std::runtime_error("Wait for the current file operation to finish");
        if (IsProject(scene) && !sky.empty())
            throw std::invalid_argument("Open a project by itself, then choose a new environment");
        if (!scene.empty() && !ConfirmReplacement())
            return;
        m_PendingProject = IsProject(scene) ? scene : fs::path{};
        m_Retry = {};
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
            if (std::exchange(m_CloseRequested, false) && ConfirmReplacement())
            {
                Peanut::Application::Get().Close();
                return;
            }
            if (m_DocumentSession.SaveReady())
                FinishSave();
            if (!m_Dropped.empty())
                Open(std::exchange(m_Dropped, {}));
            if (!m_Preview.Busy())
                return;
            PreviewSettings settings;
            static_cast<ProjectSettings&>(settings) = Settings();
            settings.targets = m_Display.Targets();
            if (!m_Preview.Update(settings,
                                  [this](const rt::Frame& frame, const ProjectSettings& candidate)
                                  {
                                      Present(frame, candidate.render.width, candidate.render.height,
                                              m_PendingProject.empty() ? m_UI.exposure : candidate.exposure);
                                  }))
                return;
            if (m_UI.document != m_Preview.Identity())
                AdoptDocument();
            m_UI.environmentName = m_Preview.SkyFile().empty() ? "Neutral" : Utf8(m_Preview.SkyFile().filename());
            if (m_UI.scene)
            {
                if (m_Preview.Interactive())
                    return;
                if (m_Digest && m_Preview.Pickable())
                    PrintDigest();
                std::cout << "Presented document " << m_UI.document << ": " << m_UI.sceneName
                          << ", instances=" << m_UI.scene->instances.size() << ", spp=" << m_UI.samples
                          << ", camera=" << m_UI.camera << ", sky=" << m_UI.environmentName << std::endl;
            }
        }
        catch (const ResourceIssue& issue)
        {
            try
            {
                Recover(issue);
            }
            catch (const std::exception& error)
            {
                Fail(error);
            }
            if (!m_Preview.Loading())
            {
                m_PendingProject.clear();
                m_Retry = {};
            }
        }
        catch (const std::exception& error)
        {
            if (!m_Preview.Loading())
            {
                m_PendingProject.clear();
                m_Retry = {};
            }
            Fail(error);
        }
    }

    void OnUIRender() override
    {
        const bool saving = m_DocumentSession.Saving();
        m_UI.loading = m_Preview.Loading() || saving;
        m_UI.dirty = Dirty();
        m_UI.canSave = m_Preview.CanSave();
        m_UI.busy = m_Preview.Busy() || saving;
        m_UI.pickable = m_UI.texture && m_Preview.Pickable();
        m_UI.status = saving                           ? "Saving project..."
                      : m_Preview.Interactive()        ? "Interactive preview  /  1 spp"
                      : m_UI.busy                      ? "Updating preview..."
                      : !m_UI.scene                    ? "Drop a scene or open a file"
                      : !m_UI.texture || !m_UI.canSave ? "Current edit not rendered  /  Save unavailable"
                      : m_UsedInterop                  ? "Preview ready  /  CUDA-Vulkan"
                                                       : "Preview ready  /  GPU readback";
        try
        {
            const auto previousError = m_UI.error;
            auto actions = Draw(m_UI);
            if ((actions.undo || actions.redo) && m_UI.scene && !m_UI.loading)
            {
                auto& history = m_DocumentSession.Edits();
                const bool render = actions.undo ? history.UndoAffectsScene() : history.RedoAffectsScene();
                const bool changed = actions.undo ? history.Undo(*m_UI.scene) : history.Redo(*m_UI.scene);
                if (render && changed)
                {
                    actions.motion = false;
                    actions.render = actions.sceneChanged = true;
                }
            }
            if (m_TimingStart != Clock::time_point{} &&
                (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseReleased(ImGuiMouseButton_Right)))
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
                const auto id =
                    m_Preview.Pick(static_cast<unsigned>(actions.pickX), static_cast<unsigned>(actions.pickY));
                m_UI.scene->Select(id);
            }
            if (actions.display && m_Preview.Frame().deviceOutput)
                Present(m_Preview.Frame(), m_Preview.Width(), m_Preview.Height(), m_UI.exposure);
            if (actions.render && m_UI.scene)
            {
                m_OrbitBase = Settings().orbitBase;
                if (m_UI.error == previousError)
                    m_UI.error.clear();
                if (actions.motion)
                    m_Preview.Motion(actions.sceneChanged);
                else
                    m_Preview.Request(actions.sceneChanged);
            }
            if (m_Preview.Interactive() &&
                (ImGui::IsMouseReleased(ImGuiMouseButton_Right) || ImGui::IsMouseReleased(ImGuiMouseButton_Left)))
                m_Preview.Request(false);
            if (actions.save || actions.saveAs)
                Save(actions.saveAs);
            else if (actions.openScene || actions.openEnvironment)
            {
                const auto file = ChooseFile(actions.openEnvironment ? FileDialog::Environment : FileDialog::Open);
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

    ProjectSettings Settings() const
    {
        ProjectSettings settings;
        settings.render = {kWidth,
                           kHeight,
                           static_cast<unsigned>(m_UI.samples),
                           m_Seed,
                           static_cast<unsigned>(m_UI.bounces),
                           m_Batch,
                           m_UI.camera,
                           m_UI.intensity,
                           m_UI.rotation,
                           true};
        settings.yaw = m_UI.yaw;
        settings.pitch = m_UI.pitch;
        settings.zoom = m_UI.zoom;
        settings.orbitBase = m_OrbitBase;
        if (m_UI.scene)
            settings.TrackOrbit(m_UI.scene->framing);
        settings.exposure = m_UI.exposure;
        return settings;
    }

    void AdoptDocument()
    {
        const auto& settings = m_Preview.OpenedSettings();
        m_UI.document = m_Preview.Identity();
        m_UI.scene = m_Preview.Document();
        m_UI.camera = settings.render.camera;
        m_UI.samples = static_cast<int>(settings.render.samples);
        m_UI.bounces = static_cast<int>(settings.render.bounces);
        m_UI.intensity = settings.render.intensity;
        m_UI.rotation = settings.render.rotationDegrees;
        m_UI.yaw = settings.yaw;
        m_UI.pitch = settings.pitch;
        m_UI.zoom = settings.zoom;
        m_OrbitBase = settings.orbitBase;
        m_UI.exposure = settings.exposure;
        m_Seed = settings.render.seed;
        m_Batch = settings.render.batchSamples;
        m_DocumentSession.Adopt(m_UI.document, Settings(), m_Preview.SourceFiles().sky);
        UpdateDocumentNames();
        m_PendingProject.clear();
        m_Retry = {};
    }

    void UpdateDocumentNames()
    {
        m_UI.sceneName = Utf8(m_Preview.SceneFile().filename());
        m_UI.projectName = Utf8(m_Preview.SourceFiles().project.filename());
    }

    bool Dirty() const { return m_DocumentSession.Dirty(Settings(), m_Preview.SourceFiles()); }

    bool Save(bool saveAs)
    {
        using Availability = DocumentSession::SaveAvailability;
        const auto available = m_DocumentSession.CanStartSave(m_UI.scene != nullptr, m_Preview.CanSave());
        if (available != Availability::Ready)
        {
            if (available == Availability::WaitForPreview && m_UI.error.empty())
                m_UI.error = "Save requires a completed preview. Wait for rendering or undo the failed edit.";
            return false;
        }

        const auto& sources = m_Preview.SourceFiles();
        const auto file = saveAs || sources.project.empty() ? ChooseFile(FileDialog::Save) : sources.project;
        if (file.empty())
            return false;
        m_UI.error.clear();
        return m_DocumentSession.StartSave(file, sources, m_UI.scene, Settings(), m_Preview.CanSave(), SaveProject);
    }

    bool FinishSave()
    {
        auto saved = m_DocumentSession.FinishSave(m_Preview.SourceFiles());
        if (!saved)
            return false;
        m_Preview.Saved(std::move(*saved));
        UpdateDocumentNames();
        std::cout << "Saved project: " << Utf8(m_Preview.SourceFiles().project) << std::endl;
        return true;
    }

    static DocumentSession::ReplacementChoice AskReplacement()
    {
        using Choice = DocumentSession::ReplacementChoice;
        const auto choice =
            MessageBoxW(GetActiveWindow(),
                        L"Save changes to the current project?\nChoose No to discard them, or Cancel to keep editing.",
                        L"Peanut Studio", MB_ICONWARNING | MB_YESNOCANCEL | MB_DEFBUTTON3);
        return choice == IDYES ? Choice::Save : choice == IDNO ? Choice::Discard : Choice::Cancel;
    }

    bool ConfirmReplacement()
    {
        return m_DocumentSession.ConfirmReplacement([this] { return FinishSave(); }, [this] { return Dirty(); },
                                                    AskReplacement, [this] { return Save(false); });
    }

    void Recover(const ResourceIssue& issue)
    {
        Fail(issue);
        if (m_PendingProject.empty() || m_Preview.Loading())
            return;
        const bool changed = !issue.observed.files.empty();
        const std::wstring prompt =
            (changed ? L"An asset has changed:\n" : L"An asset or one of its dependencies cannot be read:\n") +
            issue.observed.file.native() +
            (changed ? L"\n\nYes: reimport these bytes. No: locate another source. Cancel: keep the current scene."
                     : L"\n\nLocate the source file and its dependencies?");
        const auto choice =
            MessageBoxW(GetActiveWindow(), prompt.c_str(), L"Peanut Studio — Project resources",
                        MB_ICONWARNING | (changed ? MB_YESNOCANCEL | MB_DEFBUTTON3 : MB_YESNO | MB_DEFBUTTON2));
        auto& retry = issue.environment ? m_Retry.sky : m_Retry.scene;
        if (changed && choice == IDYES)
            retry = issue.observed;
        else if (choice == (changed ? IDNO : IDYES))
        {
            const auto file = ChooseFile(issue.environment ? FileDialog::Environment : FileDialog::Source);
            if (file.empty())
                return;
            retry = {};
            retry.file = file;
        }
        else
            return;
        m_UI.error.clear();
        m_Retry.revision = issue.revision;
        m_Preview.Load(m_PendingProject, {}, m_Retry);
    }

    void PrintDigest()
    {
        const auto digest = project::Hash(m_Display.ReadLinearBytes(m_Preview.Frame()));
        constexpr std::string_view hex = "0123456789abcdef";
        std::string text;
        for (auto byte : digest)
        {
            text += hex[byte >> 4];
            text += hex[byte & 15];
        }
        std::cout << "linear_rgb32_sha256=" << text << std::endl;
    }

    void Present(const rt::Frame& frame, unsigned width, unsigned height, float exposure)
    {
        const auto presented = m_Display.Present(frame, width, height, exposure, m_UI.denoise, m_UI.interop);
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
    bool m_LogFrame{}, m_Digest{}, m_CloseRequested{};
    unsigned m_Seed = 42, m_Batch = 64;
    std::vector<fs::path> m_Dropped;
    fs::path m_PendingProject;
    Relink m_Retry;
    DocumentSession m_DocumentSession;
    std::optional<FrameBounds> m_OrbitBase;
    PanelState m_UI;
    Display m_Display{kWidth, kHeight};
    Preview m_Preview; // Joins the worker before Display releases the linear slots.
    bool m_UsedInterop{};
};

std::shared_ptr<Peanut::Layer> AttachEditor(Peanut::Application& app, const std::vector<fs::path>& files,
                                            Editor::Clock::time_point start, bool digest)
{
    auto editor = std::make_shared<Editor>(start, digest);
    app.PushLayer(editor);
    if (!files.empty())
        editor->Open(files);
    return editor;
}
}
