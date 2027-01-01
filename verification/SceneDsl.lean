import PixelIndex

namespace SceneDsl

def countFor (side : Nat) : Option Nat :=
  if 1 ≤ side ∧ side ≤ 128 then some (side * side) else none

/-- Twice the signed coordinate, so odd and even sides need no rounding. -/
def twice (side cell : Nat) : Int := 2 * (cell : Int) - ((side : Int) - 1)

def coordinates (side index : Nat) : Int × Int :=
  (twice side (index % side), twice side (index / side))

theorem count_spec (side count : Nat) :
    countFor side = some count ↔ 1 ≤ side ∧ side ≤ 128 ∧ count = side * side := by
  unfold countFor
  split
  · simp_all [eq_comm]
  · rename_i invalid
    constructor
    · intro impossible
      cases impossible
    · rintro ⟨lo, hi, _⟩
      exact (invalid ⟨lo, hi⟩).elim

theorem count_bounds {side count : Nat} (accepted : countFor side = some count) :
    1 ≤ count ∧ count ≤ 16384 := by
  obtain ⟨lo, hi, rfl⟩ := (count_spec side count).mp accepted
  exact ⟨Nat.mul_le_mul lo lo, Nat.mul_le_mul hi hi⟩

private theorem twice_sub_self (x : Int) : 2 * x - x = x := by
  rw [Int.two_mul, Int.add_sub_cancel]

private theorem edge_cast {side : Nat} (positive : 0 < side) :
    (side : Int) - 1 = ((side - 1 : Nat) : Int) :=
  (Int.ofNat_sub (m := 1) positive).symm

/-- Every sample lies in the centered interval, on the side's parity lattice. -/
theorem centered_axis {side cell : Nat} (valid : cell < side) :
    -((side : Int) - 1) ≤ twice side cell ∧ twice side cell ≤ (side : Int) - 1 ∧
    (twice side cell + ((side : Int) - 1)) % 2 = 0 := by
  have edge : (cell : Int) ≤ (side : Int) - 1 := by
    rw [edge_cast (Nat.zero_lt_of_lt valid)]
    exact Int.ofNat_le.mpr (Nat.le_sub_one_of_lt valid)
  unfold twice
  refine ⟨?_, ?_, ?_⟩
  · rw [← Int.zero_sub]
    exact Int.sub_le_sub_right (Int.mul_nonneg (by decide) (Int.natCast_nonneg cell)) _
  · calc
      _ ≤ 2 * ((side : Int) - 1) - ((side : Int) - 1) :=
        Int.sub_le_sub_right (Int.mul_le_mul_of_nonneg_left edge (by decide)) _
      _ = _ := twice_sub_self _
  · rw [Int.sub_add_cancel, Int.mul_emod_right]

theorem axis_reflection {side cell : Nat} (valid : cell < side) :
    twice side (side - 1 - cell) = -twice side cell := by
  rw [twice, twice, edge_cast (Nat.zero_lt_of_lt valid), Int.ofNat_sub (Nat.le_sub_one_of_lt valid),
    Int.neg_sub]
  let e : Int := ((side - 1 : Nat) : Int)
  change 2 * (e - (cell : Int)) - e = e - 2 * (cell : Int)
  rw [Int.mul_sub, Int.sub_sub, Int.add_comm (2 * (cell : Int)) e, ← Int.sub_sub, twice_sub_self]

/-- Each in-range row-major index has bounded cell coordinates. -/
theorem index_cells {side index : Nat} (positive : 0 < side) (bound : index < side * side) :
    index % side < side ∧ index / side < side :=
  ⟨Nat.mod_lt index positive, (Nat.div_lt_iff_lt_mul positive).mpr bound⟩

/-- Every cell is reached at its row-major index, which is below the count. -/
theorem visits_cell {side x y : Nat} (hx : x < side) (hy : y < side) :
    Pixel.index side x y < side * side ∧
      coordinates side (Pixel.index side x y) = (twice side x, twice side y) := by
  have pos := Nat.zero_lt_of_lt hx
  refine ⟨Pixel.bounded hx hy, ?_⟩
  unfold coordinates Pixel.index
  rw [Nat.mul_comm y side, Nat.mul_add_mod, Nat.mod_eq_of_lt hx,
    Nat.add_comm (side * y) x, Nat.add_mul_div_left _ _ pos, Nat.div_eq_of_lt hx, Nat.zero_add]

private theorem axis_injective {side a b : Nat} (same : twice side a = twice side b) : a = b := by
  have cancel : 2 * (a : Int) = 2 * (b : Int) := by
    simpa only [twice, Int.sub_add_cancel] using congrArg (· + ((side : Int) - 1)) same
  exact Int.ofNat_inj.mp ((Int.mul_eq_mul_left_iff (by decide)).mp cancel)

/-- Equal centered coordinates cannot hide a duplicate or a missing cell. -/
theorem no_alias {side i j : Nat} (same : coordinates side i = coordinates side j) : i = j := by
  have rx : i % side = j % side := axis_injective (congrArg Prod.fst same)
  have ry : i / side = j / side := axis_injective (congrArg Prod.snd same)
  calc
    i = i % side + side * (i / side) := (Nat.mod_add_div i side).symm
    _ = j := by rw [rx, ry, Nat.mod_add_div]

structure LightGridInstance where
  id : Nat
  mesh : Nat
  material : Nat
  x2 : Int
  y2 : Int
  z2 : Int

def lightReceiver : LightGridInstance := ⟨1, 1, 1, 0, 0, 0⟩

def lightInstance (side index : Nat) : LightGridInstance :=
  let (x, y) := coordinates side index
  ⟨index + 2, 0, 0, x, y, 3⟩

def lightGridInstances (side count : Nat) : List LightGridInstance :=
  lightReceiver :: (List.range count).map (lightInstance side)

theorem light_grid_count {side count : Nat} (accepted : countFor side = some count) :
    (lightGridInstances side count).length = side * side + 1 := by
  obtain ⟨_, _, rfl⟩ := (count_spec side count).mp accepted
  simp [lightGridInstances]

theorem light_grid_bounds {side count : Nat} (accepted : countFor side = some count) :
    2 ≤ (lightGridInstances side count).length ∧
      (lightGridInstances side count).length ≤ 16385 := by
  obtain ⟨lo, hi⟩ := count_bounds accepted
  simpa only [lightGridInstances, List.length_cons, List.length_map, List.length_range] using
    And.intro (Nat.succ_le_succ lo) (Nat.succ_le_succ hi)

theorem light_receiver_id_ne (side index : Nat) :
    lightReceiver.id ≠ (lightInstance side index).id :=
  Nat.ne_of_lt (Nat.succ_lt_succ (Nat.zero_lt_succ index))

theorem light_index_unique {side i j : Nat}
    (same : (lightInstance side i).id = (lightInstance side j).id) : i = j :=
  Nat.add_right_cancel same

theorem light_id_bounds {side count index : Nat} (valid : index < count) :
    2 ≤ (lightInstance side index).id ∧
      (lightInstance side index).id ≤ (lightGridInstances side count).length := by
  refine ⟨Nat.succ_le_succ (Nat.succ_le_succ (Nat.zero_le index)), ?_⟩
  rw [lightGridInstances, List.length_cons, List.length_map, List.length_range]
  exact Nat.succ_le_succ (Nat.succ_le_of_lt valid)

end SceneDsl
