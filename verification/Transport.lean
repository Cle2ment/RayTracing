import Std

namespace Transport

/-- Exact sample mean as (sum, count), with no quotient for an empty batch. -/
def average (xs : List Nat) : Nat × Nat := (xs.sum, xs.length)

theorem average_append (xs ys : List Nat) :
    average (xs ++ ys) =
      ((average xs).1 + (average ys).1, (average xs).2 + (average ys).2) := by
  simp [average, List.sum_append]

private theorem sum_bounds (xs : List Nat) (lo hi : Nat)
    (h : ∀ x ∈ xs, lo ≤ x ∧ x ≤ hi) :
    lo * xs.length ≤ xs.sum ∧ xs.sum ≤ hi * xs.length := by
  induction xs with
  | nil => exact ⟨Nat.le_refl 0, Nat.le_refl 0⟩
  | cons x xs ih =>
    have hx := h x (.head xs)
    have hb := ih (fun y hy => h y (.tail x hy))
    change lo * (xs.length + 1) ≤ x + xs.sum ∧ x + xs.sum ≤ hi * (xs.length + 1)
    rw [Nat.mul_succ, Nat.mul_succ]
    rw [Nat.add_comm x xs.sum]
    exact ⟨Nat.add_le_add hb.1 hx.1, Nat.add_le_add hb.2 hx.2⟩

theorem average_bounds (xs : List Nat) (lo hi : Nat) (hne : xs ≠ [])
    (h : ∀ x ∈ xs, lo ≤ x ∧ x ≤ hi) :
    0 < (average xs).2 ∧
      lo * (average xs).2 ≤ (average xs).1 ∧
      (average xs).1 ≤ hi * (average xs).2 := by
  refine ⟨?_, sum_bounds xs lo hi h⟩
  cases xs with
  | nil => exact (hne rfl).elim
  | cons _ xs => exact Nat.zero_lt_succ xs.length

/-- Two power-heuristic numerators and their common denominator. -/
def power (a b : Nat) : Nat × Nat × Nat := (a^2, b^2, a^2 + b^2)

theorem power_normalized {a b : Nat} (h : 0 < a + b) :
    0 < (power a b).2.2 ∧
      (power a b).2.2 = (power b a).2.2 ∧
      (power a b).1 + (power b a).1 = (power a b).2.2 ∧
      (power a b).1 ≤ (power a b).2.2 ∧ (power b a).1 ≤ (power a b).2.2 := by
  have ha' : a^2 ≤ a^2 + b^2 := Nat.le_add_right _ _
  have hb' : b^2 ≤ a^2 + b^2 := by
    rw [Nat.add_comm]
    exact Nat.le_add_right _ _
  refine ⟨?_, Nat.add_comm _ _, rfl, ha', hb'⟩
  rcases Nat.eq_zero_or_pos a with rfl | ha
  · exact Nat.lt_of_lt_of_le (Nat.pow_pos (Nat.zero_add b ▸ h)) hb'
  · exact Nat.lt_of_lt_of_le (Nat.pow_pos ha) ha'

/-- Surviving contribution for survival probability p/q. -/
def roulette (x p q : Nat) : Nat × Nat := (x * q, p)

/-- Survivor probability times the compensated sample, plus the zero-valued
termination branch, is exactly the incoming sample (cross-multiplied). -/
theorem roulette_unbiased (x : Nat) {p q : Nat} (hp : 0 < p) (hpq : p ≤ q) :
    0 < q ∧ 0 < (roulette x p q).2 ∧
      p * (roulette x p q).1 + (q - p) * 0 = x * (q * (roulette x p q).2) := by
  refine ⟨Nat.lt_of_lt_of_le hp hpq, hp, ?_⟩
  simp only [roulette, Nat.mul_zero, Nat.add_zero]
  rw [← Nat.mul_assoc, Nat.mul_comm p x, Nat.mul_assoc, Nat.mul_comm p q]

/-- Schlick reflectance for f0 = f/q and mu = m/q. -/
def schlick (f m q : Nat) : Nat × Nat :=
  (f * q^5 + (q - f) * (q - m)^5, q^6)

theorem schlick_bounded {f m q : Nat} (hq : 0 < q) (hf : f ≤ q) (hm : m ≤ q) :
    0 < (schlick f m q).2 ∧
      f * q^5 ≤ (schlick f m q).1 ∧ (schlick f m q).1 ≤ (schlick f m q).2 := by
  have hcomp : q - m ≤ q := calc
    q - m ≤ q - m + m := Nat.le_add_right _ _
    _ = q := Nat.sub_add_cancel hm
  have hm' : (q - m)^5 ≤ q^5 := Nat.pow_le_pow_left hcomp 5
  have hgap : q - f + f = q := Nat.sub_add_cancel hf
  refine ⟨Nat.pow_pos hq, Nat.le_add_right _ _, ?_⟩
  change f * q^5 + (q - f) * (q - m)^5 ≤ q^6
  calc
    _ ≤ f * q^5 + (q - f) * q^5 :=
      Nat.add_le_add_left (Nat.mul_le_mul_left _ hm') _
    _ = (f + (q - f)) * q^5 := (Nat.add_mul _ _ _).symm
    _ = q * q^5 := by rw [Nat.add_comm f, hgap]
    _ = q^6 := (Nat.mul_comm q (q^5)).trans (Nat.pow_succ q 5).symm

/-- Convert an area density using jacNum/jacDen = dω/dA. -/
def areaToSolidAngle (a b jacNum jacDen : Nat) : Nat × Nat := (a * jacDen, b * jacNum)

/-- Multiplication by the Jacobian recovers the original density. -/
theorem area_normalized {a b j k : Nat} (hb : 0 < b) (hj : 0 < j) (hk : 0 < k) :
    0 < ((areaToSolidAngle a b j k).2 * k) ∧
      ((areaToSolidAngle a b j k).1 * j) * b = a * ((areaToSolidAngle a b j k).2 * k) := by
  refine ⟨Nat.mul_pos (Nat.mul_pos hb hj) hk, ?_⟩
  change ((a * k) * j) * b = a * ((b * j) * k)
  calc
    _ = a * (k * (j * b)) := by simp only [Nat.mul_assoc]
    _ = _ := by rw [Nat.mul_comm j b, Nat.mul_comm k (b * j)]

end Transport
