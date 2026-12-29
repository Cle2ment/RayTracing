import Std

namespace Interop

/-- One CUDA/Vulkan shared buffer. State codes are Initial, Pending (Vulkan
in flight), Free, Writing, Signaled, Ready, Retired, Destroyed (0 through 7).
Events 0 through 7 are Release, Fence, Acquire, Signal, Sync, Copy, Drain,
Destroy. Fence, Sync and Drain represent successful completion evidence;
merely attempting the corresponding operation is not an event. -/
def transition (state event : Nat) : Option Nat :=
  if event = 0 ∧ state = 0 then some 1
  else if event = 1 ∧ state = 1 then some 2
  else if event = 2 ∧ state = 2 then some 3
  else if event = 3 ∧ state = 3 then some 4
  else if event = 4 ∧ state = 4 then some 5
  else if event = 5 ∧ state = 5 then some 1
  else if event = 6 ∧ (state = 3 ∨ state = 4) then some 6
  else if event = 7 ∧ (state = 0 ∨ state = 2 ∨ state = 5 ∨ state = 6) then some 7
  else none

private theorem event_codes : ∀ event : Nat,
    event = 0 ∨ event = 1 ∨ event = 2 ∨ event = 3 ∨ event = 4 ∨
      event = 5 ∨ event = 6 ∨ event = 7 ∨ 7 < event
  | 0 => by simp
  | 1 => by simp
  | 2 => by simp
  | 3 => by simp
  | 4 => by simp
  | 5 => by simp
  | 6 => by simp
  | 7 => by simp
  | n + 8 => by
    have h : 7 < n + 8 := Nat.le_add_left _ _
    simp [h]

/-- The complete transition relation, including rejection of unknown codes. -/
theorem transition_iff (state event next : Nat) :
    transition state event = some next ↔
      (state = 0 ∧ event = 0 ∧ next = 1) ∨
      (state = 1 ∧ event = 1 ∧ next = 2) ∨
      (state = 2 ∧ event = 2 ∧ next = 3) ∨
      (state = 3 ∧ event = 3 ∧ next = 4) ∨
      (state = 4 ∧ event = 4 ∧ next = 5) ∨
      (state = 5 ∧ event = 5 ∧ next = 1) ∨
      ((state = 3 ∨ state = 4) ∧ event = 6 ∧ next = 6) ∨
      ((state = 0 ∨ state = 2 ∨ state = 5 ∨ state = 6) ∧ event = 7 ∧ next = 7) := by
  rcases event_codes event with rfl | rfl | rfl | rfl | rfl | rfl | rfl | rfl | h
  · rcases Decidable.em (state = 0) with hp | hp <;> simp [transition, hp, eq_comm]
  · rcases Decidable.em (state = 1) with hp | hp <;> simp [transition, hp, eq_comm]
  · rcases Decidable.em (state = 2) with hp | hp <;> simp [transition, hp, eq_comm]
  · rcases Decidable.em (state = 3) with hp | hp <;> simp [transition, hp, eq_comm]
  · rcases Decidable.em (state = 4) with hp | hp <;> simp [transition, hp, eq_comm]
  · rcases Decidable.em (state = 5) with hp | hp <;> simp [transition, hp, eq_comm]
  · rcases Decidable.em (state = 3 ∨ state = 4) with hp | hp <;> simp [transition, hp, eq_comm]
  · rcases Decidable.em (state = 0 ∨ state = 2 ∨ state = 5 ∨ state = 6) with hp | hp <;>
      simp [transition, hp, eq_comm]
  · have exclude (k : Nat) (hk : k ≤ 7) : event ≠ k :=
      fun he => Nat.not_lt_of_ge (he.symm ▸ hk) h
    simp [transition, exclude 0 (by decide), exclude 1 (by decide), exclude 2 (by decide),
      exclude 3 (by decide), exclude 4 (by decide), exclude 5 (by decide),
      exclude 6 (by decide), exclude 7 (by decide)]

/-- A rejected event is observable as `none` but leaves the slot unchanged. -/
def advance (state event : Nat) : Nat := (transition state event).getD state

theorem rejected_stutters {state event : Nat} (h : transition state event = none) :
    advance state event = state := by
  simp [advance, h]

/-- The only Vulkan submissions are the initial release and a copy after Sync. -/
theorem submit_authorized {state event : Nat} (h : transition state event = some 1) :
    (state = 0 ∧ event = 0) ∨ (state = 5 ∧ event = 5) := by
  rw [transition_iff] at h
  simpa using h

/-- CUDA can only acquire a Free slot, and only Fence leaves Pending. -/
theorem acquire_authorized {state event : Nat} (h : transition state event = some 3) :
    state = 2 ∧ event = 2 := by
  rw [transition_iff] at h
  simpa using h

theorem pending_requires_fence {event next : Nat} (h : transition 1 event = some next) :
    event = 1 ∧ next = 2 := by
  rw [transition_iff] at h
  simpa [eq_comm] using h

/-- Destroy needs a slot with neither Vulkan nor CUDA work outstanding.
For an abandoned active CUDA write, only successful Drain grants Retired. -/
theorem destroy_requires_idle {state event : Nat} (h : transition state event = some 7) :
    event = 7 ∧ (state = 0 ∨ state = 2 ∨ state = 5 ∨ state = 6) := by
  rw [transition_iff] at h
  simpa [and_comm] using h

theorem retire_requires_drain {state event : Nat} (h : transition state event = some 6) :
    event = 6 ∧ (state = 3 ∨ state = 4) := by
  rw [transition_iff] at h
  simpa [and_comm] using h

theorem destroyed_terminal (event : Nat) : transition 7 event = none := by
  cases h : transition 7 event with
  | none => rfl
  | some next =>
    rw [transition_iff] at h
    simp at h

theorem duplicate_event_rejected {state event next : Nat}
    (h : transition state event = some next) : transition next event = none := by
  cases h' : transition next event with
  | none => rfl
  | some after =>
    rw [transition_iff] at h h'
    rcases h with ⟨_, rfl, rfl⟩ | ⟨_, rfl, rfl⟩ | ⟨_, rfl, rfl⟩ | ⟨_, rfl, rfl⟩ |
      ⟨_, rfl, rfl⟩ | ⟨_, rfl, rfl⟩ | ⟨_, rfl, rfl⟩ | ⟨_, rfl, rfl⟩
    all_goals simp at h'

/-- Run a trace, treating rejected requests as stutters. -/
def run (state : Nat) : List Nat → Nat
  | [] => state
  | event :: rest => run (advance state event) rest

private theorem undrained_write_preserved {state event : Nat}
    (hp : state = 3 ∨ state = 4) (hs : event ≠ 4) (hd : event ≠ 6) :
    advance state event = 3 ∨ advance state event = 4 := by
  rcases hp with rfl | rfl
  · rcases Decidable.em (event = 3) with he | he <;> simp [advance, transition, he, hd]
  · simp [advance, transition, hs, hd]

/-- Without a confirmed Sync or Drain, even an arbitrary trace of requests
cannot free, submit, or destroy a slot with a CUDA write outstanding. -/
theorem undrained_trace_keeps_cuda_ownership {state : Nat} (events : List Nat)
    (hp : state = 3 ∨ state = 4) (h : ∀ event ∈ events, event ≠ 4 ∧ event ≠ 6) :
    run state events = 3 ∨ run state events = 4 := by
  induction events generalizing state with
  | nil => exact hp
  | cons event rest ih =>
    have he := h event (.head rest)
    exact ih (undrained_write_preserved hp he.1 he.2) (fun e hm => h e (.tail event hm))

theorem destroyed_absorbing (events : List Nat) : run 7 events = 7 := by
  induction events with
  | nil => rfl
  | cons event rest ih => simpa [run, advance, destroyed_terminal] using ih

/-- Fence and Acquire give CUDA write ownership; Signal and Sync hand it back
for a Vulkan copy, which returns the buffer to Pending. -/
def cycle : List Nat := [1, 2, 3, 4, 5]

theorem round_trip : run 0 [0] = 1 ∧ run 1 [1, 2, 3, 4] = 5 ∧ run 1 cycle = 1 :=
  ⟨rfl, rfl, rfl⟩

theorem cycles_repeat (n : Nat) : run 1 (List.flatten (List.replicate n cycle)) = 1 := by
  induction n with
  | zero => rfl
  | succ n ih =>
    rw [List.replicate_succ]
    change run 1 (List.flatten (List.replicate n cycle)) = 1
    exact ih

/-- An asynchronously completed frame belongs to the current request only
when both its document and revision match. Zero is not a wildcard. -/
def acceptFrame (runningDoc runningRevision requestedDoc requestedRevision : Nat) : Bool :=
  decide (runningDoc = requestedDoc ∧ runningRevision = requestedRevision)

theorem accept_frame_iff (doc rev requestedDoc requestedRev : Nat) :
    acceptFrame doc rev requestedDoc requestedRev = true ↔
      doc = requestedDoc ∧ rev = requestedRev := by
  simp [acceptFrame]

theorem stale_frame_rejected {doc rev requestedDoc requestedRev : Nat}
    (h : doc ≠ requestedDoc ∨ rev ≠ requestedRev) :
    acceptFrame doc rev requestedDoc requestedRev = false := by
  cases ha : acceptFrame doc rev requestedDoc requestedRev with
  | false => rfl
  | true =>
    rw [accept_frame_iff] at ha
    rcases h with h | h
    · exact (h ha.1).elim
    · exact (h ha.2).elim

end Interop
