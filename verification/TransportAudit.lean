import Lean
import Transport

-- Independent acceptance types and executable formulas.
example (xs : List Nat) : Transport.average xs = (xs.sum, xs.length) := rfl

example (xs ys : List Nat) :
    ((xs ++ ys).sum, (xs ++ ys).length) = (xs.sum + ys.sum, xs.length + ys.length) :=
  Transport.average_append xs ys

example (xs : List Nat) (lo hi : Nat) (hne : xs ≠ [])
    (h : ∀ x ∈ xs, lo ≤ x ∧ x ≤ hi) :
    0 < xs.length ∧ lo * xs.length ≤ xs.sum ∧ xs.sum ≤ hi * xs.length :=
  Transport.average_bounds xs lo hi hne h

example (a b : Nat) : Transport.power a b = (a^2, b^2, a^2 + b^2) := rfl

example {a b : Nat} (h : 0 < a + b) :
    0 < (Transport.power a b).2.2 ∧
      (Transport.power a b).2.2 = (Transport.power b a).2.2 ∧
      (Transport.power a b).1 + (Transport.power b a).1 = (Transport.power a b).2.2 ∧
      (Transport.power a b).1 ≤ (Transport.power a b).2.2 ∧
      (Transport.power b a).1 ≤ (Transport.power a b).2.2 :=
  Transport.power_normalized h

example (x p q : Nat) : Transport.roulette x p q = (x * q, p) := rfl

example (x : Nat) {p q : Nat} (hp : 0 < p) (hpq : p ≤ q) :
    0 < q ∧ 0 < p ∧ p * (x * q) + (q - p) * 0 = x * (q * p) :=
  Transport.roulette_unbiased x hp hpq

example (f m q : Nat) : Transport.schlick f m q =
    (f * q^5 + (q - f) * (q - m)^5, q^6) := rfl

example {f m q : Nat} (hq : 0 < q) (hf : f ≤ q) (hm : m ≤ q) :
    0 < q^6 ∧ f * q^5 ≤ f * q^5 + (q - f) * (q - m)^5 ∧
      f * q^5 + (q - f) * (q - m)^5 ≤ q^6 :=
  Transport.schlick_bounded hq hf hm

example (a b j k : Nat) : Transport.areaToSolidAngle a b j k = (a * k, b * j) := rfl

example {a b j k : Nat} (hb : 0 < b) (hj : 0 < j) (hk : 0 < k) :
    0 < (b * j) * k ∧ ((a * k) * j) * b = a * ((b * j) * k) :=
  Transport.area_normalized hb hj hk

open Lean in
run_cmd do
  let env ← getEnv
  let some idx := env.getModuleIdx? `Transport | throwError "missing proof module"
  let names := env.header.moduleData[idx.toNat]!.constNames
  if names.isEmpty then throwError "no declarations to audit"
  for name in names do
    for dep in ← collectAxioms name do
      unless dep == ``propext do
        throwError "{name} depends on unapproved axiom {dep}"

#print axioms Transport.average_append
#print axioms Transport.average_bounds
#print axioms Transport.power_normalized
#print axioms Transport.roulette_unbiased
#print axioms Transport.schlick_bounded
#print axioms Transport.area_normalized
