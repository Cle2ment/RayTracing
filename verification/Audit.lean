import Lean
import PixelIndex

-- Independent acceptance statements: changes to the model must still meet these types.
example (w h n x y : Nat) : Pixel.checked w h n x y =
    if 0 < w ∧ 0 < h ∧ w * h = n ∧ n < 2^32 ∧ x < w ∧ y < h
    then some (y * w + x) else none := rfl

example {w h x y : Nat} (hx : x < w) (hy : y < h) :
    y * w + x < w * h := Pixel.bounded hx hy

example {w x y a b : Nat} (hx : x < w) (ha : a < w)
    (eq : y * w + x = b * w + a) : x = a ∧ y = b := Pixel.injective hx ha eq

example {w h x y : Nat} (hx : x < w) (hy : y < h) (cap : w * h < 2^32) :
    (UInt32.ofNat y * UInt32.ofNat w).toNat = y * w ∧
    (UInt32.ofNat y * UInt32.ofNat w + UInt32.ofNat x).toNat = y * w + x :=
  Pixel.exact32 hx hy cap

open Lean in
run_cmd do
  let env ← getEnv
  let some idx := env.getModuleIdx? `PixelIndex | throwError "missing proof module"
  let names := env.header.moduleData[idx.toNat]!.constNames
  if names.isEmpty then throwError "no declarations to audit"
  for name in names do
    for dep in ← collectAxioms name do
      unless dep == ``propext do
        throwError "{name} depends on unapproved axiom {dep}"

#print axioms Pixel.bounded
#print axioms Pixel.injective
#print axioms Pixel.exact32
