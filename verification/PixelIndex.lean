import Std

namespace Pixel

/-- Mathematical row-major offset. Inputs are natural numbers, not wrapping words. -/
def index (width x y : Nat) : Nat := y * width + x

/-- The executable model returns no offset for an invalid launch or coordinate. -/
def checked (w h count x y : Nat) : Option Nat :=
  if 0 < w ∧ 0 < h ∧ w * h = count ∧ count < 2^32 ∧ x < w ∧ y < h then
    some (index w x y)
  else
    none

theorem bounded {w h x y : Nat} (hx : x < w) (hy : y < h) :
    index w x y < w * h := by
  calc
    y * w + x < y * w + w := Nat.add_lt_add_left hx _
    _ = (y + 1) * w := (Nat.succ_mul y w).symm
    _ ≤ h * w := Nat.mul_le_mul_right w hy
    _ = w * h := Nat.mul_comm _ _

private theorem earlier {w x y x' y' : Nat} (hx : x < w) (hy : y < y') :
    index w x y < index w x' y' := by
  have lt := bounded hx hy
  rw [Nat.mul_comm w y'] at lt
  exact Nat.lt_of_lt_of_le lt (Nat.le_add_right _ _)

theorem injective {w x y x' y' : Nat} (hx : x < w) (hx' : x' < w)
    (eq : index w x y = index w x' y') : x = x' ∧ y = y' := by
  have rows : y = y' := by
    rcases Nat.lt_trichotomy y y' with lt | same | gt
    · exact False.elim (Nat.ne_of_lt (earlier hx lt) eq)
    · exact same
    · exact False.elim (Nat.ne_of_lt (earlier hx' gt) eq.symm)
  subst y'
  exact ⟨Nat.add_left_cancel eq, rfl⟩

/-- Both the intermediate product and final addition are exact on UInt32. -/
theorem exact32 {w h x y : Nat} (hx : x < w) (hy : y < h) (cap : w * h < 2^32) :
    (UInt32.ofNat y * UInt32.ofNat w).toNat = y * w ∧
    (UInt32.ofNat y * UInt32.ofNat w + UInt32.ofNat x).toNat = index w x y := by
  have hw := Nat.lt_of_le_of_lt (Nat.le_mul_of_pos_right w (Nat.zero_lt_of_lt hy)) cap
  have hh := Nat.lt_of_le_of_lt (Nat.le_mul_of_pos_left h (Nat.zero_lt_of_lt hx)) cap
  have sum := Nat.lt_trans (bounded hx hy) cap
  have prod := Nat.lt_of_le_of_lt (Nat.le_add_right (y * w) x) sum
  have mul : (UInt32.ofNat y * UInt32.ofNat w).toNat = y * w := by
    rw [UInt32.toNat_mul, UInt32.toNat_ofNat_of_lt' (Nat.lt_trans hy hh),
        UInt32.toNat_ofNat_of_lt' hw, Nat.mod_eq_of_lt prod]
  refine ⟨mul, ?_⟩
  rw [UInt32.toNat_add, mul, UInt32.toNat_ofNat_of_lt' (Nat.lt_trans hx hw)]
  exact Nat.mod_eq_of_lt sum

end Pixel
