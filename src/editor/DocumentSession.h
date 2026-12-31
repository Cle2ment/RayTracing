#pragma once

#include "../project/History.h"
#include "../project/Project.h"

#include <cstdint>
#include <functional>
#include <future>
#include <optional>

namespace studio
{
// Editor-thread state. The worker receives only a copy of the editable workspace,
// project settings and asset descriptors, never a render packet or a window.
class DocumentSession
{
public:
    enum class SaveAvailability
    {
        Unavailable,
        WaitForPreview,
        Ready
    };
    enum class ReplacementChoice
    {
        Save,
        Discard,
        Cancel
    };
    using SaveAction =
        std::function<Sources(const std::filesystem::path&, const Sources&, const Workspace&, const ProjectSettings&)>;

    // Each adopted document has a distinct, nonzero identity.
    void Adopt(std::uint64_t identity, ProjectSettings settings, Asset sky);
    History& Edits() noexcept { return m_History; }
    bool Dirty(const ProjectSettings& settings, const Sources& sources) const;

    SaveAvailability CanStartSave(bool hasWorkspace, bool previewCanSave) const noexcept;
    bool StartSave(const std::filesystem::path& file, const Sources& sources, const Workspace* workspace,
                   ProjectSettings settings, bool previewCanSave, SaveAction save);
    bool Saving() const noexcept { return m_Pending.has_value(); }
    bool SaveReady() const;
    // May block and propagate a save error. No sources are published for a superseded document.
    std::optional<Sources> FinishSave(const Sources& currentSources);

    // finishSave must publish a successful result before isDirty is queried again.
    bool ConfirmReplacement(const std::function<bool()>& finishSave, const std::function<bool()>& isDirty,
                            const std::function<ReplacementChoice()>& choose, const std::function<bool()>& startSave);

private:
    struct PendingSave
    {
        std::uint64_t identity;
        History::Checkpoint history;
        ProjectSettings settings;
        Sources sources;
        std::future<Sources> result;
    };

    std::uint64_t m_Identity{};
    History m_History;
    ProjectSettings m_SavedSettings;
    Asset m_SavedSky;
    std::optional<PendingSave> m_Pending;
};
}
