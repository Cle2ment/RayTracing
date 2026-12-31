#include "../../src/editor/DocumentSession.h"

#include <exception>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace
{
using namespace studio;
using Choice = DocumentSession::ReplacementChoice;

void Check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

struct Document
{
    ProjectSettings settings;
    Sources sources;
    Workspace workspace;
    DocumentSession session;

    Document() { session.Adopt(1, settings, sources.sky); }

    bool Dirty() const { return session.Dirty(settings, sources); }

    void Edit(unsigned slot)
    {
        session.Edits().Before(workspace, 1);
        workspace.slot = slot;
    }

    bool Finish()
    {
        auto saved = session.FinishSave(sources);
        if (!saved)
            return false;
        sources = std::move(*saved);
        return true;
    }

    bool Start(bool canSave = true)
    {
        return session.StartSave("saved.peanut", sources, &workspace, settings, canSave,
                                 [](const auto& file, const Sources& input, const Workspace&, const ProjectSettings&)
                                 {
                                     auto saved = input;
                                     saved.project = file;
                                     saved.relinked = false;
                                     return saved;
                                 });
    }
};

void SaveAvailabilityAndDirty()
{
    using Availability = DocumentSession::SaveAvailability;
    DocumentSession empty;
    Document doc;
    Check(empty.CanStartSave(true, true) == Availability::Unavailable, "Save without adopted document");
    Check(doc.session.CanStartSave(false, true) == Availability::Unavailable, "Save without workspace");
    Check(doc.session.CanStartSave(true, false) == Availability::WaitForPreview && !doc.Start(false),
          "Save before preview completion");

    Check(!doc.Dirty(), "Adopted document must start clean");
    doc.settings.exposure = 1;
    Check(doc.Dirty(), "Exposure edit not tracked");
    doc.settings.exposure = 0;
    Check(!doc.Dirty(), "Reverting a settings edit should be clean");
    doc.sources.sky.file = "changed.hdr";
    Check(doc.Dirty(), "Environment path not tracked");
    doc.sources.sky = {};
    Check(!doc.Dirty(), "Reverting the environment should be clean");
    doc.sources.relinked = true;
    Check(doc.Dirty(), "Relink not tracked");
    Check(doc.Start() && doc.Finish() && !doc.Dirty(), "Saving a relink should clear the dirty state");
}

void SaveWhileEditing()
{
    Document doc;
    doc.Edit(1);
    doc.settings.exposure = 1;
    doc.sources.sky.file = "sky.hdr";
    doc.sources.relinked = true;
    std::promise<void> release;
    auto ready = release.get_future().share();
    Check(doc.session.StartSave("copy.peanut", doc.sources, &doc.workspace, doc.settings, true,
                                [ready](const auto& file, const Sources& sources, const Workspace& workspace,
                                        const ProjectSettings& settings)
                                {
                                    ready.get();
                                    Check(workspace.slot == 1 && settings.exposure == 1 && sources.relinked,
                                          "Save did not get the submission snapshot");
                                    auto saved = sources;
                                    saved.project = file;
                                    saved.sky.file = "bundled/sky.hdr";
                                    saved.relinked = false;
                                    return saved;
                                }),
          "Start save");
    Check(doc.session.Saving() && !doc.session.SaveReady() && !doc.Start(), "Pending save must reject reentry");
    Check(doc.Dirty() && doc.sources.project.empty(), "Checkpoint and sources changed before save succeeded");

    doc.Edit(2);
    doc.settings.exposure = 2;
    release.set_value();
    Check(doc.Finish() && !doc.session.Saving() && doc.sources.project == "copy.peanut", "Publish successful save");
    Check(doc.Dirty(), "Edits made during the save were lost");
    doc.Edit(3); // Completing a save must not end an edit group started while saving.
    Check(doc.session.Edits().Undo(doc.workspace) && doc.workspace.slot == 1, "Undo did not find saved checkpoint");
    Check(doc.Dirty(), "Later settings edit was lost");
    doc.settings.exposure = 1;
    Check(!doc.Dirty(), "Undo and the saved settings should restore clean state");
    Check(doc.session.Edits().Redo(doc.workspace) && doc.workspace.slot == 3 && doc.Dirty(), "Redo must be dirty");
}

void Replacement()
{
    Document doc;
    const auto finish = [&] { return doc.Finish(); };
    const auto dirty = [&] { return doc.Dirty(); };
    const auto start = [&] { return doc.Start(); };
    unsigned choices = 0;
    const auto choose = [&](Choice choice)
    {
        return [&, choice]
        {
            ++choices;
            return choice;
        };
    };

    Check(doc.session.ConfirmReplacement(finish, dirty, choose(Choice::Cancel), start) && choices == 0,
          "Clean document should not prompt");
    doc.Edit(1);
    Check(!doc.session.ConfirmReplacement(finish, dirty, choose(Choice::Cancel), start) && choices == 1 && doc.Dirty(),
          "Cancel must keep the dirty document");
    Check(doc.session.ConfirmReplacement(finish, dirty, choose(Choice::Discard), start) && doc.Dirty(),
          "Discard should authorize replacement without marking saved");
    Check(!doc.session.ConfirmReplacement(finish, dirty, choose(Choice::Save), [&] { return doc.Start(false); }),
          "Unavailable preview must block replacement");
    Check(!doc.session.ConfirmReplacement(finish, dirty, choose(Choice::Save),
                                          [&]
                                          {
                                              return doc.session.StartSave(
                                                  {}, doc.sources, &doc.workspace, doc.settings, true,
                                                  [](const auto&, const auto&, const auto&, const auto&) -> Sources
                                                  { throw std::logic_error("writer called without a path"); });
                                          }) &&
              !doc.session.Saving(),
          "Cancelled path must block replacement without starting a save");

    const auto changedWhileSaving = [&]
    {
        const bool started = doc.Start();
        doc.settings.exposure = 2;
        return started;
    };
    Check(!doc.session.ConfirmReplacement(finish, dirty, choose(Choice::Save), changedWhileSaving) && doc.Dirty(),
          "Saving an earlier revision must not authorize replacement");
    Check(doc.Start(), "Start pending save before replacement");
    const auto choicesBefore = choices;
    Check(doc.session.ConfirmReplacement(finish, dirty, choose(Choice::Cancel), start) && !doc.Dirty() &&
              choices == choicesBefore,
          "Finish a pending save before checking whether to prompt");
    doc.Edit(2);
    Check(doc.session.ConfirmReplacement(finish, dirty, choose(Choice::Save), start) && !doc.Dirty(),
          "Replacement should proceed after successfully saving the current revision");
}

void FailureBlocksReplacement()
{
    for (bool alreadyPending : {false, true})
    {
        Document doc;
        doc.Edit(1);
        const auto start = [&]
        {
            return doc.session.StartSave("failed.peanut", doc.sources, &doc.workspace, doc.settings, true,
                                         [](const auto&, const auto&, const auto&, const auto&) -> Sources
                                         { throw std::runtime_error("write failed"); });
        };
        if (alreadyPending)
            Check(start(), "Start failing pending save");

        unsigned prompts = 0;
        bool allowed = false, failed = false;
        try
        {
            allowed = doc.session.ConfirmReplacement([&] { return doc.Finish(); }, [&] { return doc.Dirty(); },
                                                     [&]
                                                     {
                                                         ++prompts;
                                                         return Choice::Save;
                                                     },
                                                     start);
        }
        catch (const std::runtime_error& error)
        {
            failed = std::string_view(error.what()) == "write failed";
        }
        Check(!allowed && failed && !doc.session.Saving() && doc.Dirty() && doc.sources.project.empty(),
              "Failed save must block replacement and leave the old checkpoint");
        Check(prompts == (alreadyPending ? 0u : 1u), "Pending failure should surface before asking to discard");
        Check(doc.session.Edits().Undo(doc.workspace) && !doc.Dirty(), "Failed save replaced the original checkpoint");
        Check(doc.Start() && doc.Finish(), "Failed save should permit a retry");
    }
}

void StaleSave()
{
    Document doc;
    doc.Edit(1);
    Check(doc.Start(), "Start save on the old document");
    doc.session.Adopt(2, doc.settings, {});
    doc.Edit(2); // The new history can reuse the old document's revision number.
    Check(!doc.Finish() && doc.sources.project.empty() && doc.Dirty(), "An old result changed the replacement");

    Check(doc.Start(), "Start save with the original sources");
    doc.sources.sky.file = "new.hdr";
    Check(!doc.Finish() && doc.sources.project.empty() && doc.Dirty(), "A stale result changed the source binding");
}
}

int main()
{
    try
    {
        SaveAvailabilityAndDirty();
        SaveWhileEditing();
        Replacement();
        FailureBlocksReplacement();
        StaleSave();
        std::cout << "DocumentSession: 5 CPU scenarios passed\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
