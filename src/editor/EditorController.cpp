#include "EditorController.h"
#include "../project/ProjectFiles.h"

#include <iostream>
#include <stdexcept>
#include <utility>

namespace studio
{
namespace fs = std::filesystem;
using project::Utf8;

EditorController::EditorController(EditorHost& host, DisplayTargets targets)
    : m_Host(host), m_Targets(targets), m_Edits(m_State, m_DocumentSession.Edits())
{
    if (!targets.capacity)
        throw std::invalid_argument("The editor needs device targets for presentation");
}

void EditorController::Open(const std::vector<fs::path>& files)
{
    m_Edits.EndGesture();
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
    m_State.error.clear();
}

void EditorController::Update()
{
    try
    {
        if (m_DocumentSession.SaveReady())
            FinishSave();
        if (!m_Dropped.empty())
            Open(std::exchange(m_Dropped, {}));
        if (!m_Preview.Busy())
            return;
        PreviewSettings settings;
        static_cast<ProjectSettings&>(settings) = Settings();
        settings.targets = m_Targets;
        if (!m_Preview.Update(settings,
                              [this](const rt::Frame& frame, const ProjectSettings& candidate, PreviewSize size)
                              {
                                  Present(frame, size.width, size.height,
                                          m_PendingProject.empty() ? m_State.display.exposure : candidate.exposure);
                                  m_State.frameWidth = candidate.render.width;
                                  m_State.frameHeight = candidate.render.height;
                              }))
            return;
        if (m_State.document != m_Preview.Identity())
            AdoptDocument();
        m_State.environmentName = m_Preview.SkyFile().empty() ? "Neutral" : Utf8(m_Preview.SkyFile().filename());
        if (m_State.scene)
        {
            if (m_Preview.Interactive())
                return;
            if (m_Preview.Pickable())
                m_Host.InspectFrame(m_Preview.Frame());
            std::cout << "Presented document " << m_State.document << ": " << m_State.sceneName
                      << ", instances=" << m_State.scene->instances.size() << ", spp=" << m_State.sampling.samples
                      << ", camera=" << m_State.sampling.camera << ", sky=" << m_State.environmentName << std::endl;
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

void EditorController::BeginFrame()
{
    const bool saving = m_DocumentSession.Saving();
    m_State.loading = m_Preview.Loading() || saving;
    m_State.dirty = Dirty();
    m_State.canSave = m_Preview.CanSave();
    m_State.busy = m_Preview.Busy() || saving;
    m_State.pickable = m_State.HasImage() && m_Preview.Pickable();
    m_State.status = saving                                    ? "Saving project..."
                     : m_Preview.Interactive()                 ? "Interactive preview  /  1 spp"
                     : m_State.busy                            ? "Updating preview..."
                     : !m_State.scene                          ? "Drop a scene or open a file"
                     : !m_State.HasImage() || !m_State.canSave ? "Current edit not rendered  /  Save unavailable"
                     : m_UsedInterop                           ? "Preview ready  /  CUDA-Vulkan"
                                                               : "Preview ready  /  GPU readback";
    m_State.canUndo = m_DocumentSession.Edits().CanUndo();
    m_State.canRedo = m_DocumentSession.Edits().CanRedo();
    m_PreviousSampling = m_State.sampling;
    m_PreviousDisplay = m_State.display;
    m_PreviousError = m_State.error;
}

void EditorController::Apply(Actions actions)
{
    m_Edits.ApplyHistory(actions);
    if (actions.dismiss)
        m_State.error.clear();
    if (actions.pickX >= 0 && actions.pickY >= 0 && m_State.pickable)
    {
        const auto id = m_Preview.Pick(static_cast<unsigned>(actions.pickX), static_cast<unsigned>(actions.pickY));
        m_Edits.Select(id);
    }
    // Invalidate the old revision even if redisplaying it with new display settings throws.
    if ((actions.render || m_State.sampling != m_PreviousSampling) && m_State.scene)
    {
        m_OrbitBase = Settings().orbitBase;
        if (m_State.error == m_PreviousError)
            m_State.error.clear();
        if (actions.motion)
            m_Preview.Motion(actions.sceneChanged);
        else
            m_Preview.Request(actions.sceneChanged);
    }
    if (m_Preview.Interactive() && actions.released)
        m_Preview.Request(false);
    if (m_State.display != m_PreviousDisplay && m_Preview.Frame().deviceOutput)
        Present(m_Preview.Frame(), m_Preview.Width(), m_Preview.Height(), m_State.display.exposure);
    if (actions.save || actions.saveAs)
        Save(actions.saveAs);
    else if (actions.openScene || actions.openEnvironment)
    {
        const auto file = m_Host.Choose(actions.openEnvironment ? FileDialog::Environment : FileDialog::Open);
        if (!file.empty())
            Open({file});
    }
}

ProjectSettings EditorController::Settings() const
{
    ProjectSettings settings;
    settings.render = {m_State.sampling.outputWidth,
                       m_State.sampling.outputHeight,
                       static_cast<unsigned>(m_State.sampling.samples),
                       m_Seed,
                       static_cast<unsigned>(m_State.sampling.bounces),
                       m_Batch,
                       m_State.sampling.camera,
                       m_State.sampling.intensity,
                       m_State.sampling.rotation,
                       true};
    settings.yaw = m_State.sampling.yaw;
    settings.pitch = m_State.sampling.pitch;
    settings.zoom = m_State.sampling.zoom;
    settings.orbitBase = m_OrbitBase;
    if (m_State.scene)
        settings.TrackOrbit(m_State.scene->framing);
    settings.exposure = m_State.display.exposure;
    return settings;
}

void EditorController::AdoptDocument()
{
    const auto& settings = m_Preview.OpenedSettings();
    m_State.document = m_Preview.Identity();
    m_Edits.Bind(m_Preview.Document());
    m_State.sampling.camera = settings.render.camera;
    m_State.sampling.outputWidth = settings.render.width;
    m_State.sampling.outputHeight = settings.render.height;
    m_State.sampling.samples = static_cast<int>(settings.render.samples);
    m_State.sampling.bounces = static_cast<int>(settings.render.bounces);
    m_State.sampling.intensity = settings.render.intensity;
    m_State.sampling.rotation = settings.render.rotationDegrees;
    m_State.sampling.yaw = settings.yaw;
    m_State.sampling.pitch = settings.pitch;
    m_State.sampling.zoom = settings.zoom;
    m_OrbitBase = settings.orbitBase;
    m_State.display.exposure = settings.exposure;
    m_Seed = settings.render.seed;
    m_Batch = settings.render.batchSamples;
    m_DocumentSession.Adopt(m_State.document, Settings(), m_Preview.SourceFiles().sky);
    UpdateDocumentNames();
    m_PendingProject.clear();
    m_Retry = {};
}

void EditorController::UpdateDocumentNames()
{
    m_State.sceneName = Utf8(m_Preview.SceneFile().filename());
    m_State.projectName = Utf8(m_Preview.SourceFiles().project.filename());
}

bool EditorController::Dirty() const
{
    return m_DocumentSession.Dirty(Settings(), m_Preview.SourceFiles());
}

bool EditorController::Save(bool saveAs)
{
    m_Edits.EndGesture();
    using Availability = DocumentSession::SaveAvailability;
    const auto available = m_DocumentSession.CanStartSave(m_State.scene != nullptr, m_Preview.CanSave());
    if (available != Availability::Ready)
    {
        if (available == Availability::WaitForPreview && m_State.error.empty())
            m_State.error = "Save requires a completed preview. Wait for rendering or undo the failed edit.";
        return false;
    }

    const auto& sources = m_Preview.SourceFiles();
    const auto file = saveAs || sources.project.empty() ? m_Host.Choose(FileDialog::Save) : sources.project;
    if (file.empty())
        return false;
    m_State.error.clear();
    return m_DocumentSession.StartSave(file, sources, m_State.scene, Settings(), m_Preview.CanSave(), SaveProject);
}

bool EditorController::FinishSave()
{
    auto saved = m_DocumentSession.FinishSave(m_Preview.SourceFiles());
    if (!saved)
        return false;
    m_Preview.Saved(std::move(*saved));
    UpdateDocumentNames();
    std::cout << "Saved project: " << Utf8(m_Preview.SourceFiles().project) << std::endl;
    return true;
}

bool EditorController::ConfirmReplacement()
{
    m_Edits.EndGesture();
    return m_DocumentSession.ConfirmReplacement([this] { return FinishSave(); }, [this] { return Dirty(); }, [this]
                                                { return m_Host.AskReplacement(); }, [this] { return Save(false); });
}

void EditorController::Recover(const ResourceIssue& issue)
{
    Fail(issue);
    if (m_PendingProject.empty() || m_Preview.Loading())
        return;
    const bool changed = !issue.observed.files.empty();
    const auto choice = m_Host.AskResource(issue.observed.file, changed);
    auto& retry = issue.environment ? m_Retry.sky : m_Retry.scene;
    if (changed && choice == EditorHost::ResourceChoice::Reimport)
        retry = issue.observed;
    else if (choice == EditorHost::ResourceChoice::Locate)
    {
        const auto file = m_Host.Choose(issue.environment ? FileDialog::Environment : FileDialog::Source);
        if (file.empty())
            return;
        retry = {};
        retry.file = file;
    }
    else
        return;
    m_State.error.clear();
    m_Retry.revision = issue.revision;
    m_Preview.Load(m_PendingProject, {}, m_Retry);
}

void EditorController::Present(const rt::Frame& frame, unsigned width, unsigned height, float exposure)
{
    auto result = m_Host.Present(frame, width, height, exposure, m_State.display.denoise, m_State.display.interop);
    m_State.width = width;
    m_State.height = height;
    m_UsedInterop = result.interop;
    if (!result.warning.empty())
    {
        m_State.display.interop = false;
        m_State.error = std::move(result.warning);
    }
}

void EditorController::Fail(const std::exception& error)
{
    m_State.error = error.what();
    std::cerr << "Editor: " << error.what() << '\n';
}

}
