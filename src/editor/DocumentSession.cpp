#include "DocumentSession.h"

#include <chrono>
#include <utility>

namespace studio
{
namespace
{
bool SameSources(const Sources& a, const Sources& b)
{
    return a.scene == b.scene && a.sky == b.sky && a.project == b.project && a.revision == b.revision &&
           a.relinked == b.relinked;
}
}

void DocumentSession::Adopt(std::uint64_t identity, ProjectSettings settings, Asset sky)
{
    m_Identity = identity;
    m_History.Reset();
    m_SavedSettings = std::move(settings);
    m_SavedSky = std::move(sky);
}

bool DocumentSession::Dirty(const ProjectSettings& settings, const Sources& sources) const
{
    return m_Identity &&
           (m_History.Dirty() || sources.relinked || settings != m_SavedSettings || sources.sky != m_SavedSky);
}

DocumentSession::SaveAvailability DocumentSession::CanStartSave(bool hasWorkspace, bool previewCanSave) const noexcept
{
    if (!m_Identity || !hasWorkspace || Saving())
        return SaveAvailability::Unavailable;
    return previewCanSave ? SaveAvailability::Ready : SaveAvailability::WaitForPreview;
}

bool DocumentSession::StartSave(const std::filesystem::path& file, const Sources& sources, const Workspace* workspace,
                                ProjectSettings settings, bool previewCanSave, SaveAction save)
{
    if (CanStartSave(workspace != nullptr, previewCanSave) != SaveAvailability::Ready || file.empty() || !save)
        return false;

    const auto checkpoint = m_History.BeginSave();
    PendingSave pending{m_Identity, checkpoint, settings, sources, {}};
    pending.result = std::async(std::launch::async, std::move(save), file, sources, *workspace, std::move(settings));
    m_Pending.emplace(std::move(pending));
    return true;
}

bool DocumentSession::SaveReady() const
{
    using namespace std::chrono_literals;
    return Saving() && m_Pending->result.wait_for(0s) == std::future_status::ready;
}

std::optional<Sources> DocumentSession::FinishSave(const Sources& currentSources)
{
    if (!Saving())
        return std::nullopt;
    auto pending = std::exchange(m_Pending, std::nullopt);
    auto saved = pending->result.get();
    if (pending->identity != m_Identity || !SameSources(pending->sources, currentSources))
        return std::nullopt;

    m_SavedSky = saved.sky;
    m_SavedSettings = std::move(pending->settings);
    m_History.MarkSaved(pending->history);
    return saved;
}

bool DocumentSession::ConfirmReplacement(const std::function<bool()>& finishSave, const std::function<bool()>& isDirty,
                                         const std::function<ReplacementChoice()>& choose,
                                         const std::function<bool()>& startSave)
{
    if (Saving() && !finishSave())
        return false;
    if (!isDirty())
        return true;
    switch (choose())
    {
    case ReplacementChoice::Discard:
        return true;
    case ReplacementChoice::Cancel:
        return false;
    case ReplacementChoice::Save:
        return startSave() && finishSave() && !isDirty();
    }
    return false;
}
}
