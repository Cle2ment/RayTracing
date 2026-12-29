import Std

namespace Assets

/-- A primitive is accepted only if its entire range fits, even if this index alone fits. -/
def rebase (base count localIdx : Nat) : Option Nat :=
  if base + count < 2^32 ∧ localIdx < count then
    some (base + localIdx)
  else
    none

theorem rebase_some_iff {base count localIdx index : Nat} :
    rebase base count localIdx = some index ↔
      base + count < 2^32 ∧ localIdx < count ∧ index = base + localIdx := by
  by_cases h : base + count < 2^32 ∧ localIdx < count
  · simp [rebase, h, eq_comm]
  · constructor
    · simp [rebase, h]
    · intro ⟨cap, bound, _⟩
      exact False.elim (h ⟨cap, bound⟩)

theorem rebase_range {base count localIdx index : Nat}
    (ok : rebase base count localIdx = some index) :
    base ≤ index ∧ index < base + count ∧ index < 2^32 := by
  obtain ⟨cap, bound, rfl⟩ := rebase_some_iff.mp ok
  have lt := Nat.add_lt_add_left bound base
  exact ⟨Nat.le_add_right _ _, lt, Nat.lt_trans lt cap⟩

/-- A bounded reference is a valid `Fin` index; this does not model `List.get?`. -/
theorem resource_index_iff (length index : Nat) :
    index < length ↔ ∃ j : Fin length, j.val = index := by
  constructor
  · intro bound
    exact ⟨⟨index, bound⟩, rfl⟩
  · rintro ⟨j, eq⟩
    rw [← eq]
    exact j.isLt

theorem rebase_vertex_index {α : Type u} (vertices : List α)
    {base count localIdx index : Nat} (ok : rebase base count localIdx = some index)
    (fits : base + count ≤ vertices.length) :
    ∃ j : Fin vertices.length, j.val = index :=
  (resource_index_iff vertices.length index).mp
    (Nat.lt_of_lt_of_le (rebase_range ok).2.1 fits)

private theorem add_exact32 {a b : Nat} (cap : a + b < 2^32) :
    (UInt32.ofNat a + UInt32.ofNat b).toNat = a + b := by
  have ha := Nat.lt_of_le_of_lt (Nat.le_add_right a b) cap
  have hb := Nat.lt_of_le_of_lt (Nat.le_add_left b a) cap
  rw [UInt32.toNat_add, UInt32.toNat_ofNat_of_lt' ha, UInt32.toNat_ofNat_of_lt' hb]
  exact Nat.mod_eq_of_lt cap

/-- On success, both the checked range sum and the returned index sum are exact. -/
theorem rebase_exact32 {base count localIdx index : Nat}
    (ok : rebase base count localIdx = some index) :
    (UInt32.ofNat base + UInt32.ofNat count).toNat = base + count ∧
    (UInt32.ofNat base + UInt32.ofNat localIdx).toNat = index := by
  obtain ⟨cap, _, eq⟩ := rebase_some_iff.mp ok
  have indexCap := (rebase_range ok).2.2
  rw [eq] at indexCap ⊢
  exact ⟨add_exact32 cap, add_exact32 indexCap⟩

/-- The half-open primitive ranges may touch but cannot overlap. -/
theorem rebase_disjoint {base count localIdx index otherBase otherCount otherLocal other : Nat}
    (ok : rebase base count localIdx = some index)
    (otherOk : rebase otherBase otherCount otherLocal = some other)
    (separate : base + count ≤ otherBase ∨ otherBase + otherCount ≤ base) :
    index ≠ other := by
  have ⟨lo, hi, _⟩ := rebase_range ok
  have ⟨otherLo, otherHi, _⟩ := rebase_range otherOk
  rcases separate with before | after
  · exact Nat.ne_of_lt (Nat.lt_of_lt_of_le hi (Nat.le_trans before otherLo))
  · exact (Nat.ne_of_lt (Nat.lt_of_lt_of_le otherHi (Nat.le_trans after lo))).symm

/-- Nonempty transitive closure of edges directed from parent to child. -/
inductive Descends {Node : Type u} (edge : Node → Node → Prop) : Node → Node → Prop
  | step {parent child} : edge parent child → Descends edge parent child
  | tail {parent mid child} :
      Descends edge parent mid → edge mid child → Descends edge parent child

theorem depth_increases {Node : Type u} {edge : Node → Node → Prop} (depth : Node → Nat)
    (cert : ∀ ⦃parent child⦄, edge parent child → depth parent < depth child)
    {parent child : Node} (chain : Descends edge parent child) : depth parent < depth child := by
  induction chain with
  | step e => exact cert e
  | tail _ e ih => exact Nat.lt_trans ih (cert e)

theorem acyclic {Node : Type u} {edge : Node → Node → Prop} (depth : Node → Nat)
    (cert : ∀ ⦃parent child⦄, edge parent child → depth parent < depth child)
    (node : Node) : ¬ Descends edge node node :=
  fun chain => (Nat.lt_irrefl _) (depth_increases depth cert chain)

/-- The ID at a zero-based offset in a batch whose first free ID is `first`. -/
def allocatedId (first offset : Nat) : Nat := first + offset

theorem allocated_id_order {first : Nat} (nonzero : 0 < first) (offset : Nat) :
    0 < allocatedId first offset ∧
      ∀ {later : Nat}, offset < later → allocatedId first offset < allocatedId first later :=
  ⟨Nat.lt_of_lt_of_le nonzero (Nat.le_add_right _ _), fun h => Nat.add_lt_add_left h first⟩

theorem allocated_id_unique {first a b : Nat} (eq : allocatedId first a = allocatedId first b) :
    a = b :=
  Nat.add_left_cancel eq

theorem allocated_id_fresh {first previous : Nat} (older : previous < first) (offset : Nat) :
    allocatedId first offset ≠ previous :=
  (Nat.ne_of_lt (Nat.lt_of_lt_of_le older (Nat.le_add_right _ _))).symm

/-- Accumulate a root-to-node path of local maps, with the outermost ancestor applied last. -/
def world {Point : Type u} (path : List (Point → Point)) : Point → Point :=
  path.foldl Function.comp id

private theorem fold_child {Point : Type u} (ancestors : List (Point → Point))
    (parentWorld childLocal : Point → Point) (point : Point) :
    ((ancestors ++ [childLocal]).foldl Function.comp parentWorld) point =
      (ancestors.foldl Function.comp parentWorld) (childLocal point) := by
  induction ancestors generalizing parentWorld with
  | nil => rfl
  | cons localMap rest ih => exact ih (parentWorld ∘ localMap)

theorem world_child {Point : Type u} (ancestors : List (Point → Point))
    (childLocal : Point → Point) (point : Point) :
    world (ancestors ++ [childLocal]) point = world ancestors (childLocal point) :=
  fold_child ancestors id childLocal point

private theorem compose_path {Point : Type u} (path : List (Point → Point))
    (parentWorld : Point → Point) (point : Point) :
    (path.foldl Function.comp parentWorld) point =
      parentWorld (path.foldr (fun localMap next => localMap ∘ next) id point) := by
  induction path generalizing parentWorld with
  | nil => rfl
  | cons localMap rest ih => exact ih (parentWorld ∘ localMap)

theorem world_path {Point : Type u} (path : List (Point → Point)) (point : Point) :
    world path point = path.foldr (fun localMap next => localMap ∘ next) id point :=
  compose_path path id point

/-- Build a candidate without mutating the original, and commit only on success. -/
def replaceDocument {Document Input Error : Type} (original : Document)
    (build : Input → Except Error Document) (input : Input) : Document × Except Error Unit :=
  match build input with
  | .ok candidate => (candidate, .ok ())
  | .error err => (original, .error err)

theorem replace_failure {Document Input Error : Type} {original : Document}
    {build : Input → Except Error Document} {input : Input} {err : Error}
    (failed : build input = .error err) :
    replaceDocument original build input = (original, .error err) := by
  simp [replaceDocument, failed]

theorem replace_success {Document Input Error : Type} {original candidate : Document}
    {build : Input → Except Error Document} {input : Input}
    (built : build input = .ok candidate) :
    replaceDocument original build input = (candidate, .ok ()) := by
  simp [replaceDocument, built]

end Assets
