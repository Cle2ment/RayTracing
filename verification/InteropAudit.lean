import Lean
import Interop

-- Independent acceptance types: fix the whole transition table and frame gate.
example (state event next : Nat) :
    Interop.transition state event = some next ↔
      (state = 0 ∧ event = 0 ∧ next = 1) ∨
      (state = 1 ∧ event = 1 ∧ next = 2) ∨
      (state = 2 ∧ event = 2 ∧ next = 3) ∨
      (state = 3 ∧ event = 3 ∧ next = 4) ∨
      (state = 4 ∧ event = 4 ∧ next = 5) ∨
      (state = 5 ∧ event = 5 ∧ next = 1) ∨
      ((state = 3 ∨ state = 4) ∧ event = 6 ∧ next = 6) ∨
      ((state = 0 ∨ state = 2 ∨ state = 5 ∨ state = 6) ∧ event = 7 ∧ next = 7) :=
  Interop.transition_iff state event next

example {state event : Nat} (h : Interop.transition state event = none) :
    Interop.advance state event = state := Interop.rejected_stutters h

example {state event : Nat} (h : Interop.transition state event = some 1) :
    (state = 0 ∧ event = 0) ∨ (state = 5 ∧ event = 5) := Interop.submit_authorized h

example {state event : Nat} (h : Interop.transition state event = some 3) :
    state = 2 ∧ event = 2 := Interop.acquire_authorized h

example {event next : Nat} (h : Interop.transition 1 event = some next) :
    event = 1 ∧ next = 2 := Interop.pending_requires_fence h

example {state event : Nat} (h : Interop.transition state event = some 7) :
    event = 7 ∧ (state = 0 ∨ state = 2 ∨ state = 5 ∨ state = 6) :=
  Interop.destroy_requires_idle h

example {state event : Nat} (h : Interop.transition state event = some 6) :
    event = 6 ∧ (state = 3 ∨ state = 4) := Interop.retire_requires_drain h

example (event : Nat) : Interop.transition 7 event = none := Interop.destroyed_terminal event

example (events : List Nat) : Interop.run 7 events = 7 := Interop.destroyed_absorbing events

example {state event next : Nat} (h : Interop.transition state event = some next) :
    Interop.transition next event = none := Interop.duplicate_event_rejected h

example (state : Nat) (event : Nat) (rest : List Nat) :
    Interop.run state (event :: rest) =
      Interop.run ((Interop.transition state event).getD state) rest := rfl

example {state : Nat} (events : List Nat) (hp : state = 3 ∨ state = 4)
    (h : ∀ event ∈ events, event ≠ 4 ∧ event ≠ 6) :
    Interop.run state events = 3 ∨ Interop.run state events = 4 :=
  Interop.undrained_trace_keeps_cuda_ownership events hp h

example : Interop.run 0 [0] = 1 ∧ Interop.run 1 [1, 2, 3, 4] = 5 ∧
    Interop.run 1 [1, 2, 3, 4, 5] = 1 := Interop.round_trip

example (n : Nat) : Interop.run 1 (List.flatten (List.replicate n [1, 2, 3, 4, 5])) = 1 :=
  Interop.cycles_repeat n

example (doc rev requestedDoc requestedRev : Nat) :
    Interop.acceptFrame doc rev requestedDoc requestedRev = true ↔
      doc = requestedDoc ∧ rev = requestedRev :=
  Interop.accept_frame_iff doc rev requestedDoc requestedRev

example {doc rev requestedDoc requestedRev : Nat}
    (h : doc ≠ requestedDoc ∨ rev ≠ requestedRev) :
    Interop.acceptFrame doc rev requestedDoc requestedRev = false :=
  Interop.stale_frame_rejected h

open Lean in
run_cmd do
  let env ← getEnv
  let some idx := env.getModuleIdx? `Interop | throwError "missing proof module"
  let names := env.header.moduleData[idx.toNat]!.constNames
  if names.isEmpty then throwError "no declarations to audit"
  for name in names do
    for dep in ← collectAxioms name do
      unless dep == ``propext do
        throwError "{name} depends on unapproved axiom {dep}"

#print axioms Interop.transition_iff
#print axioms Interop.rejected_stutters
#print axioms Interop.submit_authorized
#print axioms Interop.acquire_authorized
#print axioms Interop.pending_requires_fence
#print axioms Interop.destroy_requires_idle
#print axioms Interop.retire_requires_drain
#print axioms Interop.destroyed_terminal
#print axioms Interop.destroyed_absorbing
#print axioms Interop.duplicate_event_rejected
#print axioms Interop.undrained_trace_keeps_cuda_ownership
#print axioms Interop.round_trip
#print axioms Interop.cycles_repeat
#print axioms Interop.stale_frame_rejected
