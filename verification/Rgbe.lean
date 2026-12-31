import Std

namespace Rgbe

/-- Offset into the decompressed RLE scanline, whose planes are R, G, B, E. -/
def planeIndex (width x channel : Nat) : Nat := channel * width + x

def rgbOffset (x component : Nat) : Nat := 24 * x + 4 * component

/-- Fields are numbered in order: PDF, threshold, alias. -/
def samplingOffset (x field : Nat) : Nat := 24 * x + 12 + 4 * field

/-- Production accepts RLE rows of widths 8 through 16384 (inclusive). -/
def validWidth (width : Nat) : Prop := 8 ≤ width ∧ width ≤ 16384

theorem plane_bounds {w x c : Nat} (hx : x < w) (hc : c < 4) :
    c * w ≤ planeIndex w x c ∧ planeIndex w x c < (c + 1) * w ∧
      planeIndex w x c < 4 * w := by
  have upper : planeIndex w x c < (c + 1) * w := by
    rw [planeIndex, Nat.add_mul, Nat.one_mul]
    exact Nat.add_lt_add_left hx _
  exact ⟨Nat.le_add_right _ _, upper,
    Nat.lt_of_lt_of_le upper (Nat.mul_le_mul_right w hc)⟩

private theorem plane_before {w x y c d : Nat} (hx : x < w) (hc : c < d) :
    planeIndex w x c < planeIndex w y d := by
  calc
    planeIndex w x c < (c + 1) * w := by
      rw [planeIndex, Nat.add_mul, Nat.one_mul]
      exact Nat.add_lt_add_left hx _
    _ ≤ d * w := Nat.mul_le_mul_right w hc
    _ ≤ planeIndex w y d := Nat.le_add_right _ _

theorem plane_injective {w x y c d : Nat} (hx : x < w) (hy : y < w)
    (eq : planeIndex w x c = planeIndex w y d) : x = y ∧ c = d := by
  rcases Nat.lt_trichotomy c d with lt | same | gt
  · exact False.elim (Nat.ne_of_lt (plane_before hx lt) eq)
  · subst d
    exact ⟨Nat.add_left_cancel eq, rfl⟩
  · exact False.elim (Nat.ne_of_lt (plane_before hy gt) eq.symm)

/-- Even the row sizes (not just the valid offsets) fit in a 32-bit word. -/
theorem row_sizes_fit_u32 {w : Nat} (hw : validWidth w) :
    4 * w < 2^32 ∧ 24 * w < 2^32 := by
  exact ⟨Nat.lt_of_le_of_lt (Nat.mul_le_mul_left 4 hw.2) (by decide),
    Nat.lt_of_le_of_lt (Nat.mul_le_mul_left 24 hw.2) (by decide)⟩

private theorem rgb_end {x c : Nat} (hc : c < 3) : rgbOffset x c + 4 ≤ 24 * x + 12 := by
  have le := Nat.mul_le_mul_left 4 (Nat.succ_le_of_lt hc)
  simpa [rgbOffset, Nat.mul_succ, Nat.add_assoc] using Nat.add_le_add_left le (24 * x)

private theorem next_texel {x y : Nat} (h : x < y) : 24 * x + 24 ≤ 24 * y := by
  simpa [Nat.mul_succ] using Nat.mul_le_mul_left 24 (Nat.succ_le_of_lt h)

theorem rgb_write_range {w x c : Nat} (hx : x < w) (hc : c < 3) :
    24 * x ≤ rgbOffset x c ∧ rgbOffset x c + 4 ≤ 24 * x + 12 ∧
      rgbOffset x c + 4 ≤ 24 * w := by
  have bound := rgb_end (x := x) hc
  exact ⟨Nat.le_add_right _ _, bound, Nat.le_trans bound
    (Nat.le_trans (Nat.add_le_add_left (by decide : 12 ≤ 24) _) (next_texel hx))⟩

private theorem rgb_texel_before {x y c d : Nat} (h : x < y) (hc : c < 3) :
    rgbOffset x c + 4 ≤ rgbOffset y d :=
  Nat.le_trans (rgb_write_range h hc).2.2 (Nat.le_add_right _ _)

private theorem rgb_component_before {x c d : Nat} (h : c < d) :
    rgbOffset x c + 4 ≤ rgbOffset x d := by
  have le := Nat.mul_le_mul_left 4 (Nat.succ_le_of_lt h)
  simpa [rgbOffset, Nat.mul_succ, Nat.add_assoc] using Nat.add_le_add_left le (24 * x)

/-- The four-byte RGB slots are disjoint even across adjacent texels. -/
theorem rgb_writes_disjoint {x y c d : Nat} (hc : c < 3) (hd : d < 3)
    (hne : x ≠ y ∨ c ≠ d) :
    rgbOffset x c + 4 ≤ rgbOffset y d ∨ rgbOffset y d + 4 ≤ rgbOffset x c := by
  rcases Nat.lt_trichotomy x y with lt | same | gt
  · exact Or.inl (rgb_texel_before lt hc)
  · subst y
    rcases Nat.lt_trichotomy c d with lt | same | gt
    · exact Or.inl (rgb_component_before lt)
    · exact False.elim (hne.elim (fun h => h rfl) (fun h => h same))
    · exact Or.inr (rgb_component_before gt)
  · exact Or.inr (rgb_texel_before gt hd)

/-- An RGB write cannot overlap any sampling field, in its own or another texel. -/
theorem rgb_sampling_disjoint {x y c f : Nat} (hc : c < 3) (hf : f < 3) :
    rgbOffset x c + 4 ≤ samplingOffset y f ∨ samplingOffset y f + 4 ≤ rgbOffset x c := by
  rcases Nat.lt_or_ge y x with lt | le
  · apply Or.inr
    have endBound : samplingOffset y f + 4 ≤ 24 * y + 24 := by
      have le := Nat.mul_le_mul_left 4 (Nat.succ_le_of_lt hf)
      simpa [samplingOffset, Nat.mul_succ, Nat.add_assoc] using
        Nat.add_le_add_left le (24 * y + 12)
    exact Nat.le_trans endBound (Nat.le_trans (next_texel lt) (Nat.le_add_right _ _))
  · apply Or.inl
    exact Nat.le_trans (rgb_end hc)
      (Nat.le_trans (Nat.add_le_add_right (Nat.mul_le_mul_left 24 le) 12) (Nat.le_add_right _ _))

/-- Source offset and RGB word starts affected by perturbing one input byte.
    The differential uses nonzero mantissas and an exponent far from rounding limits. -/
def mutation (w x c : Nat) : Option (Nat × List Nat) :=
  if 8 ≤ w ∧ w ≤ 16384 ∧ x < w ∧ c < 4 then
    some (planeIndex w x c,
      if c = 3 then [rgbOffset x 0, rgbOffset x 1, rgbOffset x 2] else [rgbOffset x c])
  else none

end Rgbe
