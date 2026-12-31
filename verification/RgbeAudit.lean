import Lean
import Rgbe

-- Independent types for the concrete four-plane and 24-byte layouts.
example (w x c : Nat) : Rgbe.planeIndex w x c = c * w + x := rfl

example {w x c : Nat} (hx : x < w) (hc : c < 4) :
    c * w ≤ c * w + x ∧ c * w + x < (c + 1) * w ∧ c * w + x < 4 * w :=
  Rgbe.plane_bounds hx hc

example {w x y c d : Nat} (hx : x < w) (hy : y < w) (eq : c * w + x = d * w + y) :
    x = y ∧ c = d :=
  Rgbe.plane_injective hx hy eq

example {w : Nat} (hw : 8 ≤ w ∧ w ≤ 16384) : 4 * w < 2^32 ∧ 24 * w < 2^32 :=
  Rgbe.row_sizes_fit_u32 hw

example {w x c : Nat} (hx : x < w) (hc : c < 3) :
    24 * x ≤ 24 * x + 4 * c ∧ 24 * x + 4 * c + 4 ≤ 24 * x + 12 ∧
      24 * x + 4 * c + 4 ≤ 24 * w :=
  Rgbe.rgb_write_range hx hc

example {x y c d : Nat} (hc : c < 3) (hd : d < 3) (hne : x ≠ y ∨ c ≠ d) :
    24 * x + 4 * c + 4 ≤ 24 * y + 4 * d ∨
      24 * y + 4 * d + 4 ≤ 24 * x + 4 * c :=
  Rgbe.rgb_writes_disjoint hc hd hne

example {x y c f : Nat} (hc : c < 3) (hf : f < 3) :
    24 * x + 4 * c + 4 ≤ 24 * y + 12 + 4 * f ∨
      24 * y + 12 + 4 * f + 4 ≤ 24 * x + 4 * c :=
  Rgbe.rgb_sampling_disjoint hc hf

example (w x c : Nat) :
    Rgbe.mutation w x c =
      if 8 ≤ w ∧ w ≤ 16384 ∧ x < w ∧ c < 4 then
        some (c * w + x, if c = 3 then [24 * x, 24 * x + 4, 24 * x + 8] else [24 * x + 4 * c])
      else none := by
  simp [Rgbe.mutation, Rgbe.planeIndex, Rgbe.rgbOffset]

open Lean in
run_cmd do
  let env ← getEnv
  let some idx := env.getModuleIdx? `Rgbe | throwError "missing proof module"
  let names := env.header.moduleData[idx.toNat]!.constNames
  if names.isEmpty then throwError "no declarations to audit"
  for name in names do
    for dep in ← collectAxioms name do
      unless dep == ``propext do
        throwError "{name} depends on unapproved axiom {dep}"

#print axioms Rgbe.plane_bounds
#print axioms Rgbe.plane_injective
#print axioms Rgbe.row_sizes_fit_u32
#print axioms Rgbe.rgb_write_range
#print axioms Rgbe.rgb_writes_disjoint
#print axioms Rgbe.rgb_sampling_disjoint
