#include "../../src/editor/PreviewSchedule.h"

#include <chrono>
#include <iostream>
#include <stdexcept>

namespace
{
using studio::PreviewSchedule;
using namespace std::chrono_literals;
constexpr PreviewSchedule::TimePoint kNow{};

void Check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

PreviewSchedule::Job Start(PreviewSchedule& schedule)
{
    const auto job = schedule.Start();
    Check(job.has_value(), "Expected a queued job");
    return *job;
}

void Publish(PreviewSchedule& schedule)
{
    Check(schedule.CanPublish(), "Expected a current job");
    schedule.Complete(true);
}

PreviewSchedule::Version Open(PreviewSchedule& schedule)
{
    Check(!schedule.Busy() && !schedule.CanSave(), "An empty preview should be idle and unsaveable");
    Check(!schedule.Load(true) && schedule.Loading() && schedule.Busy(), "Initial load should not cancel work");
    const auto first = Start(schedule);
    Check(!first.fast && first.version.document != 0 && schedule.Presented().document == 0 && !schedule.CanSave(),
          "Starting an initial load must not publish its document");
    Publish(schedule);
    Check(!schedule.Loading() && !schedule.Busy() && schedule.CanSave() && schedule.Presented() == first.version,
          "Publishing the first full frame should enable saving");
    return first.version;
}

void MotionCoalescesAndRefines()
{
    PreviewSchedule schedule;
    const auto opened = Open(schedule);
    schedule.Request(false);
    const auto full = Start(schedule);
    Check(schedule.Motion(kNow, false) && !schedule.CanPublish() && !schedule.Start(),
          "The first motion must revoke a full frame but not reuse its occupied slot");
    schedule.Complete(false);
    Check(schedule.Presented() == opened, "Discarding revoked work changed the visible revision");

    const auto first = Start(schedule);
    Check(first.fast && first.version.revision > full.version.revision && first.version.document == opened.document,
          "Motion must get a fresh fast revision of the same document");
    Check(!schedule.Motion(kNow + 40ms, true) && !schedule.Motion(kNow + 70ms, false) && schedule.CanPublish(),
          "Ordinary motion must not revoke an in-flight fast frame");
    Publish(schedule);
    Check(schedule.Presented() == first.version && schedule.Interactive() && !schedule.CanSave(),
          "A fast frame must not unlock save or end interaction");

    schedule.QueueRefinement(kNow + 160ms);
    const auto latest = Start(schedule);
    Check(latest.fast && latest.sceneChanged && latest.version.revision == first.version.revision + 1,
          "Queued motion must coalesce into one fast revision without losing scene edits");
    Publish(schedule);
    schedule.QueueRefinement(kNow + 179ms);
    Check(!schedule.Start() && schedule.Busy(), "Refinement started before 110 ms after the latest motion");
    schedule.QueueRefinement(kNow + 180ms);
    const auto refined = Start(schedule);
    Check(!refined.fast && !refined.sceneChanged && !schedule.Interactive() &&
              refined.version.revision > latest.version.revision && !schedule.CanSave(),
          "The deadline must queue a full revision, not make the fast frame saveable");
    Publish(schedule);
    Check(schedule.CanSave() && schedule.Presented() == refined.version, "Full refinement did not unlock saving");

    schedule.Motion(kNow + 200ms, false);
    Start(schedule);
    schedule.QueueRefinement(kNow + 310ms);
    Check(schedule.CanPublish() && !schedule.Start(), "The refine deadline must not revoke an active fast job");
    Publish(schedule);
    schedule.QueueRefinement(kNow + 310ms);
    Check(!Start(schedule).fast, "A fast job finishing after the deadline missed its refinement");
    Publish(schedule);
}

void FullRequestSupersedesMotion()
{
    PreviewSchedule schedule;
    const auto opened = Open(schedule);
    schedule.Motion(kNow, true);
    const auto fast = Start(schedule);
    schedule.Motion(kNow + 10ms, false);
    Check(schedule.Request(false) && !schedule.Interactive() && !schedule.CanPublish(),
          "A full request must revoke fast work and end motion");
    Check(!schedule.Failed() && schedule.Busy() && schedule.Presented() == opened,
          "Failure from revoked fast work discarded its replacement");
    const auto full = Start(schedule);
    Check(!full.fast && full.sceneChanged && full.version.revision > fast.version.revision,
          "The replacement must retain pending edits and use a fresh full revision");
    Publish(schedule);
    schedule.QueueRefinement(kNow + 1s);
    Check(!schedule.Start() && schedule.CanSave(), "Superseded motion must not cause a later refinement");
}

void CurrentFailures()
{
    PreviewSchedule schedule;
    const auto opened = Open(schedule);
    schedule.Motion(kNow, false);
    const auto failedFast = Start(schedule);
    schedule.Motion(kNow + 10ms, true);
    Check(!schedule.Failed() && schedule.Interactive() && !schedule.CanSave(),
          "A failed fast frame must preserve newer motion");
    const auto latest = Start(schedule);
    Check(latest.fast && latest.sceneChanged && latest.version.revision > failedFast.version.revision,
          "A failed fast frame lost the queued edits");
    Check(!schedule.Failed() && !schedule.Interactive() && !schedule.Busy() && !schedule.CanSave() &&
              schedule.Presented() == opened,
          "Failure without queued motion should keep the old frame but must not allow saving stale edits");
    schedule.QueueRefinement(kNow + 1s);
    Check(!schedule.Start(), "Failed motion with no queued work must not refine itself");

    schedule.Request(false);
    const auto full = Start(schedule);
    Check(full.sceneChanged && !full.fast, "A retry must retain scene edits from the rejected jobs");
    Check(!schedule.Failed() && !schedule.Busy() && !schedule.CanSave() && schedule.Presented() == opened,
          "A failed full update must not commit its revision or immediately retry");
    schedule.Request(false);
    Start(schedule);
    Publish(schedule);
    Check(schedule.CanSave(), "A subsequent successful full request did not recover saving");
}

void LoadsSupersedeAndRollBack()
{
    PreviewSchedule schedule;
    const auto opened = Open(schedule);
    schedule.Load(true);
    const auto rejected = Start(schedule);
    Check(schedule.Load(true) && !schedule.CanPublish() && schedule.Loading(),
          "Replacing an in-flight load must revoke it");
    Check(!schedule.Failed() && schedule.Loading() && schedule.Presented() == opened,
          "A stale load failure must not clear the replacement");
    const auto replacement = Start(schedule);
    Check(replacement.version.document > rejected.version.document &&
              replacement.version.revision > rejected.version.revision && schedule.CanPublish() && !schedule.CanSave(),
          "A replacement load needs a new identity and cannot be saved before publication");

    // Presentation failure is reported through the same transition as render failure.
    Check(schedule.Failed() && !schedule.Loading() && !schedule.Busy() && schedule.CanSave() &&
              schedule.Presented() == opened,
          "Rejecting a load must restore a previously saveable document and revision");

    schedule.Request(true);
    const auto edit = Start(schedule);
    Check(schedule.Load(true) && !schedule.CanPublish(), "A scene load must revoke pending presentation of an edit");
    schedule.Complete(false);
    const auto dirtyLoad = Start(schedule);
    Check(schedule.Failed() && schedule.Busy() && !schedule.Loading() && !schedule.CanSave() &&
              schedule.Presented() == opened,
          "Load rollback must not expose stale picks or saving while edits await replay");
    const auto replay = Start(schedule);
    Check(!replay.fast && replay.sceneChanged && replay.version.document == opened.document &&
              replay.version.revision > dirtyLoad.version.revision && replay.version.revision > edit.version.revision,
          "Rollback must replay edits against the old document under a fresh revision");
    Publish(schedule);

    schedule.Load(false);
    const auto environment = Start(schedule);
    Check(environment.version.document == opened.document && environment.version.revision > replay.version.revision &&
              schedule.Loading(),
          "Environment-only loads must retain document identity while advancing the revision");
    Publish(schedule);
    Check(schedule.CanSave() && !schedule.Loading() && schedule.Presented() == environment.version,
          "A successful environment load did not publish its own revision");

    schedule.Load(true);
    const auto next = Start(schedule);
    Check(next.version.document > dirtyLoad.version.document && schedule.Presented() == environment.version,
          "A fresh document must not reuse a rejected identity or displace the visible frame before publication");
    Publish(schedule);
    Check(schedule.CanSave() && !schedule.Loading() && schedule.Presented() == next.version,
          "Successful replacement must publish its document and revision together");
}

void MotionWithoutCurrentDocument()
{
    PreviewSchedule schedule;
    schedule.Load(true);
    const auto failed = Start(schedule);
    Check(schedule.Motion(kNow, false) && !schedule.Interactive() && !schedule.CanPublish(),
          "Motion during a load must behave as a full request and revoke the old job");
    schedule.Complete(false);
    const auto retry = Start(schedule);
    Check(!retry.fast && retry.version.document == failed.version.document && schedule.Loading(),
          "Motion during a load must preserve its document identity");
    Check(schedule.Failed() && !schedule.Loading() && !schedule.Busy() && !schedule.CanSave() &&
              schedule.Presented().document == 0,
          "Failure on initial load must leave an empty idle preview without replay");
    Check(!schedule.Motion(kNow + 1s, false) && !schedule.Interactive() && !Start(schedule).fast,
          "Without a document, motion must remain a full request");
    Publish(schedule);
    Check(!schedule.CanSave(), "A full job without a document must not enable saving");
}
}

int main()
{
    try
    {
        MotionCoalescesAndRefines();
        FullRequestSupersedesMotion();
        CurrentFailures();
        LoadsSupersedeAndRollBack();
        MotionWithoutCurrentDocument();
        std::cout << "Preview schedule checks passed\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
