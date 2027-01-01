import Lean
import SceneDsl

example (side count : Nat) :
    SceneDsl.countFor side = some count ↔ 1 ≤ side ∧ side ≤ 128 ∧ count = side * side :=
  SceneDsl.count_spec side count

example {side x y : Nat} (hx : x < side) (hy : y < side) :
    ∃ i, i < side * side ∧
      SceneDsl.coordinates side i =
        (2 * (x : Int) - ((side : Int) - 1), 2 * (y : Int) - ((side : Int) - 1)) ∧
      ∀ j, SceneDsl.coordinates side j = SceneDsl.coordinates side i → j = i := by
  obtain ⟨bound, cell⟩ := SceneDsl.visits_cell hx hy
  exact ⟨y * side + x, bound, cell, fun _ same => SceneDsl.no_alias same⟩

example {side count : Nat} (accepted : SceneDsl.countFor side = some count) :
    (SceneDsl.lightGridInstances side count).length = side * side + 1 ∧
    2 ≤ (SceneDsl.lightGridInstances side count).length ∧
    (SceneDsl.lightGridInstances side count).length ≤ 16385 :=
  ⟨SceneDsl.light_grid_count accepted, SceneDsl.light_grid_bounds accepted⟩

example (side count : Nat) {i j : Nat} (valid : i < count) :
    SceneDsl.lightReceiver.id = 1 ∧
    2 ≤ (SceneDsl.lightInstance side i).id ∧
    (SceneDsl.lightInstance side i).id ≤ (SceneDsl.lightGridInstances side count).length ∧
    ((SceneDsl.lightInstance side i).id = (SceneDsl.lightInstance side j).id → i = j) :=
  let bounds := SceneDsl.light_id_bounds (side := side) valid
  ⟨rfl, bounds.1, bounds.2, SceneDsl.light_index_unique (side := side)⟩

-- Audit the declarations of this module, including their transitive axioms.
open Lean in
run_cmd do
  let env ← getEnv
  let some idx := env.getModuleIdx? `SceneDsl | throwError "missing proof module"
  let names := env.header.moduleData[idx.toNat]!.constNames
  if names.isEmpty then throwError "no declarations to audit"
  for name in names do
    for dep in ← collectAxioms name do
      unless dep == ``propext do
        throwError "{name} depends on unapproved axiom {dep}"

#print axioms SceneDsl.count_spec
#print axioms SceneDsl.count_bounds
#print axioms SceneDsl.centered_axis
#print axioms SceneDsl.axis_reflection
#print axioms SceneDsl.index_cells
#print axioms SceneDsl.visits_cell
#print axioms SceneDsl.no_alias
#print axioms SceneDsl.light_grid_count
#print axioms SceneDsl.light_grid_bounds
#print axioms SceneDsl.light_receiver_id_ne
#print axioms SceneDsl.light_index_unique
#print axioms SceneDsl.light_id_bounds
