import Lean
import Project

open Project (Identity)

-- Independent acceptance types fix validation, representation and transaction behavior.
example (version : Nat) (imported saved : List Identity) (resources : Bool) :
    Project.accept version imported saved resources = true ↔
      version = 1 ∧ resources = true ∧ imported ≠ [] ∧
      saved.take imported.length = imported ∧ (saved.map Identity.id).Nodup ∧
      (∀ x ∈ saved, x.id ≠ 0 ∧ x.id ≠ x.parent) ∧
      (∀ x ∈ imported, x.source = x.id) ∧
      (∀ copy ∈ saved.drop imported.length, ∃ original ∈ imported,
        copy.source = original.id ∧ copy.parent = original.parent) :=
  Project.accept_iff version imported saved resources

example {version : Nat} {imported saved : List Identity} {resources : Bool}
    (ok : Project.accept version imported saved resources = true) :
    saved = imported ++ saved.drop imported.length := Project.stable_order ok

example (width x : Nat) :
    Project.encodeLE (width + 1) x = x % 256 :: Project.encodeLE width (x / 256) := rfl

example (byte : Nat) (tail : List Nat) :
    Project.decodeLE (byte :: tail) = byte + 256 * Project.decodeLE tail := rfl

example (width x : Nat) : ∀ byte ∈ Project.encodeLE width x, byte < 256 :=
  Project.encode_le_bytes width x

example (width x : Nat) : (Project.encodeLE width x).length = width :=
  Project.encode_le_length width x

example (width x : Nat) (fits : x < 256^width) :
    Project.decodeLE (Project.encodeLE width x) = x := Project.decode_encode_le width x fits

example (x : Identity) : Project.encode x =
    Project.encodeLE 8 x.id ++ (Project.encodeLE 8 x.source ++ Project.encodeLE 8 x.parent) := rfl

example (bytes : List Nat) : Project.decode bytes =
    ⟨Project.decodeLE (bytes.take 8), Project.decodeLE ((bytes.drop 8).take 8),
      Project.decodeLE ((bytes.drop 8).drop 8)⟩ := rfl

example (x : Identity) : (Project.encode x).length = 24 := Project.record_length x

example (x : Identity) (fits : x.id < 2^64 ∧ x.source < 2^64 ∧ x.parent < 2^64) :
    Project.decode (Project.encode x) = x := Project.decode_encode x fits

example (old imported : List Identity) (version : Nat) (resources : Bool) :
    Project.restore old version imported none resources = old :=
  Project.restore_parse_failure old version imported resources

example {old imported saved : List Identity} {version : Nat} {resources : Bool}
    (failed : Project.accept version imported saved resources = false) :
    Project.restore old version imported (some saved) resources = old :=
  Project.restore_rejected failed

example {old imported saved : List Identity} {version : Nat} {resources : Bool}
    (ok : Project.accept version imported saved resources = true)
    (fits : ∀ x ∈ saved, x.id < 2^64 ∧ x.source < 2^64 ∧ x.parent < 2^64) :
    saved ≠ [] ∧ Project.restore old version imported
      (some ((saved.map Project.encode).map Project.decode)) resources = saved :=
  Project.persistence_round_trip ok fits

-- An actual nonempty payload, with two originals in unsorted order and a copy.
example :
    let imported : List Identity := [⟨258, 258, 17⟩, ⟨3, 3, 0⟩]
    let saved : List Identity := imported ++ [⟨65541, 258, 17⟩]
    Project.restore [⟨99, 99, 0⟩] 1 imported
      (some ((saved.map Project.encode).map Project.decode)) true =
        [⟨258, 258, 17⟩, ⟨3, 3, 0⟩, ⟨65541, 258, 17⟩] := rfl

open Lean in
run_cmd do
  let env ← getEnv
  let some idx := env.getModuleIdx? `Project | throwError "missing proof module"
  let names := env.header.moduleData[idx.toNat]!.constNames
  if names.isEmpty then throwError "no declarations to audit"
  for name in names do
    for dep in ← collectAxioms name do
      unless dep == ``propext do
        throwError "{name} depends on unapproved axiom {dep}"

#print axioms Project.accept_iff
#print axioms Project.stable_order
#print axioms Project.encode_le_bytes
#print axioms Project.decode_encode_le
#print axioms Project.record_length
#print axioms Project.decode_encode
#print axioms Project.restore_parse_failure
#print axioms Project.restore_rejected
#print axioms Project.persistence_round_trip
