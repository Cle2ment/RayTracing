#pragma once

#include "../gpu/InteropProtocol.h"

#include <cassert>
#include <chrono>
#include <optional>

namespace studio
{
// UI-thread policy only. The caller submits each Job once, presents only a
// current candidate, and completes or fails the job after observing its result.
class PreviewSchedule
{
public:
    using Version = rt::display::Version;
    using TimePoint = std::chrono::steady_clock::time_point;

    struct Job
    {
        Version version;
        bool fast;
        bool sceneChanged;
    };

    bool Loading() const { return m_Loading; }
    bool Interactive() const { return m_RefineAt.has_value(); }
    bool Busy() const { return Interactive() || m_Queued || m_Running.has_value(); }
    bool CanSave() const { return HasDocument() && !Busy() && !m_Dirty && m_Presented == m_Requested; }
    Version Presented() const { return m_Presented; }

    // These input transitions return whether the caller should stop the active job.
    bool Load(bool replaceDocument)
    {
        m_Loading = true;
        m_RefineAt.reset();
        if (replaceDocument)
            m_Requested.document = ++m_NextDocument;
        return QueueRevision();
    }

    bool Request(bool sceneChanged)
    {
        MarkDirty(sceneChanged);
        m_RefineAt.reset();
        return QueueRevision();
    }

    bool Motion(TimePoint now, bool sceneChanged)
    {
        if (!HasDocument() || Loading())
            return Request(sceneChanged);

        MarkDirty(sceneChanged);
        const bool alreadyInteractive = Interactive();
        // A regular burst can settle after about four missed 60 Hz inputs.
        // Sparse wheel events keep the longer grace period to avoid wasted full frames.
        using namespace std::chrono_literals;
        if (!alreadyInteractive || now <= m_LastMotion || now - m_LastMotion > 34ms)
            m_FastIntervals = 0;
        else if (m_FastIntervals < 3)
            ++m_FastIntervals;
        m_LastMotion = now;
        m_RefineAt = now + (m_FastIntervals == 3 ? 70ms : 110ms);
        // New input replaces the queued snapshot, not the active fast revision.
        // Invalidating every active sample would starve continuous motion.
        if (!alreadyInteractive)
            return QueueRevision();
        m_Queued = true;
        return false;
    }

    void QueueRefinement(TimePoint now)
    {
        if (m_RefineAt && !m_Running && !m_Queued && now >= *m_RefineAt)
            Request(false);
    }

    std::optional<Job> Start()
    {
        if (!m_Queued || m_Running)
            return std::nullopt;
        if (Interactive())
            m_Requested.revision = ++m_NextRevision;
        m_Queued = false;
        m_Running = Job{m_Requested, Interactive(), m_SceneDirty};
        return m_Running;
    }

    bool CanPublish() const { return m_Running && m_Running->version == m_Requested; }

    // Mark publication only after the document, frame and picks have been accepted.
    // A superseded result completes the slot without changing any queued request.
    void Complete(bool presented)
    {
        assert(m_Running);
        if (presented)
        {
            m_Presented = m_Running->version;
            m_Loading = false;
            m_Dirty = m_Running->fast;
            if (!m_Queued)
                m_SceneDirty = false;
        }
        m_Running.reset();
    }

    // True means the caller must discard the pending load paths and retry data.
    bool Failed()
    {
        const bool reject = CanPublish() && !(m_Running->fast && m_Queued);
        m_Running.reset();
        if (!reject)
            return false;

        m_RefineAt.reset();
        m_Queued = false;
        if (!m_Loading)
            return false;

        m_Loading = false;
        m_Requested = m_Presented;
        // A pending edit belongs to the previous document. Give it a new
        // revision rather than making stale picking or saving available.
        if (m_Dirty && HasDocument())
            Request(false);
        return true;
    }

private:
    bool HasDocument() const { return m_Presented.document != 0; }

    bool QueueRevision()
    {
        m_Requested.revision = ++m_NextRevision;
        m_Queued = true;
        return m_Running.has_value();
    }

    void MarkDirty(bool sceneChanged)
    {
        m_Dirty = true;
        m_SceneDirty |= sceneChanged;
    }

    std::uint64_t m_NextDocument{}, m_NextRevision{};
    Version m_Requested, m_Presented;
    std::optional<Job> m_Running;
    std::optional<TimePoint> m_RefineAt;
    TimePoint m_LastMotion{};
    unsigned m_FastIntervals{};
    bool m_Queued{}, m_Dirty{}, m_SceneDirty{}, m_Loading{};
};
}
