import Std

namespace Project

structure Identity where
  id : Nat
  source : Nat
  parent : Nat
  deriving DecidableEq

-- Use constructive list reflection so the proof needs no quotient axiom.
private theorem all_true {α : Type} (p : α → Bool) (xs : List α) :
    xs.all p = true ↔ ∀ x ∈ xs, p x = true := by
  induction xs with
  | nil =>
    constructor
    · exact fun _ _ h => nomatch h
    · exact fun _ => rfl
  | cons x xs ih =>
    change (p x && xs.all p) = true ↔ ∀ y ∈ x :: xs, p y = true
    rw [Bool.and_eq_true, ih]
    constructor
    · intro h y hy
      rcases List.mem_cons.mp hy with e | hm
      · exact e.symm ▸ h.1
      · exact h.2 y hm
    · exact fun h => ⟨h x (.head xs), fun y hy => h y (.tail x hy)⟩

private theorem any_true {α : Type} (p : α → Bool) (xs : List α) :
    xs.any p = true ↔ ∃ x ∈ xs, p x = true := by
  induction xs with
  | nil =>
    constructor
    · exact fun h => nomatch h
    · exact fun ⟨_, h, _⟩ => nomatch h
  | cons x xs ih =>
    change (p x || xs.any p) = true ↔ ∃ y ∈ x :: xs, p y = true
    rw [Bool.or_eq_true, ih]
    constructor
    · intro h
      rcases h with h | ⟨y, hm, hp⟩
      · exact ⟨x, .head xs, h⟩
      · exact ⟨y, .tail x hm, hp⟩
    · intro ⟨y, hm, hp⟩
      rcases List.mem_cons.mp hm with e | hy
      · exact Or.inl (e ▸ hp)
      · exact Or.inr ⟨y, hy, hp⟩

private theorem and_true (a b : Bool) : (a && b) = true ↔ a = true ∧ b = true := by
  cases a <;> cases b <;> decide

private def uniqueIds : List Nat → Bool
  | [] => true
  | id :: rest => rest.all (fun x => decide (x ≠ id)) && uniqueIds rest
termination_by structural ids => ids

private theorem unique_ids_iff (ids : List Nat) : uniqueIds ids = true ↔ ids.Nodup := by
  induction ids with
  | nil => simp [uniqueIds]
  | cons id rest ih =>
    change (rest.all (fun x => decide (x ≠ id)) && uniqueIds rest) = true ↔ (id :: rest).Nodup
    rw [List.nodup_cons]
    constructor
    · intro h
      obtain ⟨fresh, ok⟩ := (and_true _ _).1 h
      exact ⟨fun hm => of_decide_eq_true ((all_true _ _).1 fresh id hm) rfl, ih.1 ok⟩
    · intro ⟨fresh, ok⟩
      refine (and_true _ _).2 ⟨?_, ih.2 ok⟩
      exact (all_true _ _).2 (fun _ hx => decide_eq_true (fun he => fresh (he ▸ hx)))

/-- The source contains only imported mesh instances, in source order. Group
and camera IDs, resource identity, and the asset tree are checked outside this gate. -/
def accept (version : Nat) (imported saved : List Identity) (resourcesMatch : Bool) : Bool :=
  decide (version = 1 ∧ resourcesMatch = true ∧ imported ≠ [] ∧
    saved.take imported.length = imported) &&
  uniqueIds (saved.map Identity.id) &&
  saved.all (fun x => decide (x.id ≠ 0 ∧ x.id ≠ x.parent)) &&
  imported.all (fun x => decide (x.source = x.id)) &&
  (saved.drop imported.length).all (fun copy =>
    imported.any (fun original => decide (copy.source = original.id ∧ copy.parent = original.parent)))

theorem accept_iff (version : Nat) (imported saved : List Identity) (resourcesMatch : Bool) :
    accept version imported saved resourcesMatch = true ↔
      version = 1 ∧ resourcesMatch = true ∧ imported ≠ [] ∧
      saved.take imported.length = imported ∧ (saved.map Identity.id).Nodup ∧
      (∀ x ∈ saved, x.id ≠ 0 ∧ x.id ≠ x.parent) ∧
      (∀ x ∈ imported, x.source = x.id) ∧
      (∀ copy ∈ saved.drop imported.length, ∃ original ∈ imported,
        copy.source = original.id ∧ copy.parent = original.parent) := by
  unfold accept
  constructor
  · intro ok
    obtain ⟨left, hc⟩ := (and_true _ _).1 ok
    obtain ⟨left, ho⟩ := (and_true _ _).1 left
    obtain ⟨left, hs⟩ := (and_true _ _).1 left
    obtain ⟨head, hu⟩ := (and_true _ _).1 left
    obtain ⟨hv, hr, hn, hp⟩ := of_decide_eq_true head
    refine ⟨hv, hr, hn, hp, (unique_ids_iff _).1 hu, ?_, ?_, ?_⟩
    · exact fun x hx => of_decide_eq_true ((all_true _ _).1 hs x hx)
    · exact fun x hx => of_decide_eq_true ((all_true _ _).1 ho x hx)
    · intro copy hm
      obtain ⟨original, horiginal, ok⟩ := (any_true _ _).1 ((all_true _ _).1 hc copy hm)
      exact ⟨original, horiginal, of_decide_eq_true ok⟩
  · rintro ⟨hv, hr, hn, hp, hu, hs, ho, hc⟩
    refine (and_true _ _).2 ⟨?_, ?_⟩
    · refine (and_true _ _).2 ⟨?_, ?_⟩
      · refine (and_true _ _).2 ⟨?_, ?_⟩
        · exact (and_true _ _).2 ⟨decide_eq_true ⟨hv, hr, hn, hp⟩, (unique_ids_iff _).2 hu⟩
        · exact (all_true _ _).2 (fun x hx => decide_eq_true (hs x hx))
      · exact (all_true _ _).2 (fun x hx => decide_eq_true (ho x hx))
    · refine (all_true _ _).2 (fun copy hm => (any_true _ _).2 ?_)
      obtain ⟨original, horiginal, ok⟩ := hc copy hm
      exact ⟨original, horiginal, decide_eq_true ok⟩

theorem stable_order {version : Nat} {imported saved : List Identity} {resourcesMatch : Bool}
    (h : accept version imported saved resourcesMatch = true) :
    saved = imported ++ saved.drop imported.length := by
  have hp := ((accept_iff _ _ _ _).1 h).2.2.2.1
  calc
    saved = saved.take imported.length ++ saved.drop imported.length :=
      (List.take_append_drop _ _).symm
    _ = imported ++ saved.drop imported.length := congrArg (· ++ saved.drop imported.length) hp

/-- Fixed-width encoding, low byte first. The width-8 case is the disk scalar. -/
def encodeLE : Nat → Nat → List Nat
  | 0, _ => []
  | width + 1, x => x % 256 :: encodeLE width (x / 256)

def decodeLE : List Nat → Nat
  | [] => 0
  | byte :: tail => byte + 256 * decodeLE tail

theorem encode_le_length (width x : Nat) : (encodeLE width x).length = width := by
  induction width generalizing x with
  | zero => rfl
  | succ width ih => simp [encodeLE, ih]

theorem encode_le_bytes (width x : Nat) : ∀ byte ∈ encodeLE width x, byte < 256 := by
  induction width generalizing x with
  | zero => exact fun _ h => nomatch h
  | succ width ih =>
    intro byte hb
    rcases List.mem_cons.mp hb with h | h
    · exact h.symm ▸ Nat.mod_lt _ (by decide)
    · exact ih _ _ h

theorem decode_encode_le (width x : Nat) (fits : x < 256^width) :
    decodeLE (encodeLE width x) = x := by
  induction width generalizing x with
  | zero => exact Nat.le_antisymm (Nat.zero_le x) (Nat.le_of_lt_succ fits)
  | succ width ih =>
    have hdiv : x / 256 < 256^width :=
      (Nat.div_lt_iff_lt_mul (by decide : 0 < 256)).2 (Nat.pow_succ 256 width ▸ fits)
    change x % 256 + 256 * decodeLE (encodeLE width (x / 256)) = x
    rw [ih _ hdiv]
    exact Nat.mod_add_div x 256

def encode (x : Identity) : List Nat :=
  encodeLE 8 x.id ++ (encodeLE 8 x.source ++ encodeLE 8 x.parent)

def decode (bytes : List Nat) : Identity :=
  let rest := bytes.drop 8
  ⟨decodeLE (bytes.take 8), decodeLE (rest.take 8), decodeLE (rest.drop 8)⟩

abbrev Fits (x : Identity) : Prop :=
  x.id < 256^8 ∧ x.source < 256^8 ∧ x.parent < 256^8

theorem record_length (x : Identity) : (encode x).length = 24 := by
  simp [encode, encode_le_length]

theorem decode_encode (x : Identity) (fits : Fits x) : decode (encode x) = x := by
  simp only [decode, encode]
  rw [List.take_left' (encode_le_length 8 x.id), List.drop_left' (encode_le_length 8 x.id),
    List.take_left' (encode_le_length 8 x.source), List.drop_left' (encode_le_length 8 x.source),
    decode_encode_le _ _ fits.1, decode_encode_le _ _ fits.2.1, decode_encode_le _ _ fits.2.2]

/-- Parsed candidates are transactional: neither a parse failure nor a failed
validation replaces the old ordered identities. File I/O is outside this model. -/
def restore (old : List Identity) (version : Nat) (imported : List Identity)
    (candidate : Option (List Identity)) (resourcesMatch : Bool) : List Identity :=
  match candidate with
  | none => old
  | some saved => if accept version imported saved resourcesMatch then saved else old

theorem restore_parse_failure (old : List Identity) (version : Nat) (imported : List Identity)
    (resourcesMatch : Bool) : restore old version imported none resourcesMatch = old := rfl

theorem restore_rejected {old imported saved : List Identity} {version : Nat} {resourcesMatch : Bool}
    (h : accept version imported saved resourcesMatch = false) :
    restore old version imported (some saved) resourcesMatch = old := by
  simp [restore, h]

private theorem decode_encoded_list (saved : List Identity) (fits : ∀ x ∈ saved, Fits x) :
    (saved.map encode).map decode = saved := by
  induction saved with
  | nil => rfl
  | cons x rest ih =>
    have hx := fits x (.head rest)
    have hr := ih (fun y hy => fits y (.tail x hy))
    change decode (encode x) :: ((rest.map encode).map decode) = x :: rest
    rw [decode_encode x hx, hr]

/-- Every accepted word-sized project identity payload is nonempty and loading
the actual encoded records restores every triple in exactly its saved order. -/
theorem persistence_round_trip {old imported saved : List Identity} {version : Nat}
    {resourcesMatch : Bool} (valid : accept version imported saved resourcesMatch = true)
    (fits : ∀ x ∈ saved, Fits x) :
    saved ≠ [] ∧
      restore old version imported (some ((saved.map encode).map decode)) resourcesMatch = saved := by
  have h := (accept_iff _ _ _ _).1 valid
  refine ⟨?_, ?_⟩
  · intro empty
    subst saved
    apply h.2.2.1
    simpa using h.2.2.2.1.symm
  · rw [decode_encoded_list saved fits]
    simp [restore, valid]

end Project
