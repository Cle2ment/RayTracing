import Lean
import Assets

-- Independent acceptance types for the executable model and its safety properties.
example (base count localIdx : Nat) : Assets.rebase base count localIdx =
    if base + count < 2^32 ∧ localIdx < count then some (base + localIdx) else none := rfl

example {base count localIdx index : Nat} :
    Assets.rebase base count localIdx = some index ↔
      base + count < 2^32 ∧ localIdx < count ∧ index = base + localIdx :=
  Assets.rebase_some_iff

example {base count localIdx index : Nat} (ok : Assets.rebase base count localIdx = some index) :
    base ≤ index ∧ index < base + count ∧ index < 2^32 :=
  Assets.rebase_range ok

example {α : Type u} (table : List α) (index : Nat) :
    index < table.length ↔ ∃ j : Fin table.length, j.val = index :=
  Assets.resource_index_iff table.length index

example {α : Type u} (vertices : List α) {base count localIdx index : Nat}
    (ok : Assets.rebase base count localIdx = some index)
    (fits : base + count ≤ vertices.length) :
    ∃ j : Fin vertices.length, j.val = index :=
  Assets.rebase_vertex_index vertices ok fits

example {base count localIdx index : Nat} (ok : Assets.rebase base count localIdx = some index) :
    (UInt32.ofNat base + UInt32.ofNat count).toNat = base + count ∧
    (UInt32.ofNat base + UInt32.ofNat localIdx).toNat = index :=
  Assets.rebase_exact32 ok

example {base count localIdx index otherBase otherCount otherLocal other : Nat}
    (ok : Assets.rebase base count localIdx = some index)
    (otherOk : Assets.rebase otherBase otherCount otherLocal = some other)
    (separate : base + count ≤ otherBase ∨ otherBase + otherCount ≤ base) :
    index ≠ other :=
  Assets.rebase_disjoint ok otherOk separate

example {Node : Type u} {edge : Node → Node → Prop} {parent child : Node}
    (e : edge parent child) : Assets.Descends edge parent child :=
  Assets.Descends.step e

example {Node : Type u} {edge : Node → Node → Prop} {parent mid child : Node}
    (chain : Assets.Descends edge parent mid) (e : edge mid child) :
    Assets.Descends edge parent child :=
  Assets.Descends.tail chain e

example {Node : Type u} {edge : Node → Node → Prop} (depth : Node → Nat)
    (cert : ∀ ⦃parent child⦄, edge parent child → depth parent < depth child)
    {parent child : Node} (chain : Assets.Descends edge parent child) :
    depth parent < depth child :=
  Assets.depth_increases depth cert chain

example {Node : Type u} {edge : Node → Node → Prop} (depth : Node → Nat)
    (cert : ∀ ⦃parent child⦄, edge parent child → depth parent < depth child)
    (node : Node) : ¬ Assets.Descends edge node node :=
  Assets.acyclic depth cert node

example (first offset : Nat) : Assets.allocatedId first offset = first + offset := rfl

example {first : Nat} (nonzero : 0 < first) (offset : Nat) :
    0 < Assets.allocatedId first offset ∧
      ∀ {later : Nat}, offset < later →
        Assets.allocatedId first offset < Assets.allocatedId first later :=
  Assets.allocated_id_order nonzero offset

example {first a b : Nat} (eq : Assets.allocatedId first a = Assets.allocatedId first b) :
    a = b :=
  Assets.allocated_id_unique eq

example {first previous : Nat} (older : previous < first) (offset : Nat) :
    Assets.allocatedId first offset ≠ previous :=
  Assets.allocated_id_fresh older offset

example {Point : Type u} (ancestors : List (Point → Point))
    (childLocal : Point → Point) (point : Point) :
    Assets.world (ancestors ++ [childLocal]) point = Assets.world ancestors (childLocal point) :=
  Assets.world_child ancestors childLocal point

example {Point : Type u} (path : List (Point → Point)) (point : Point) :
    Assets.world path point = path.foldr (fun localMap next => localMap ∘ next) id point :=
  Assets.world_path path point

example {Document Input Error : Type} {original : Document}
    {build : Input → Except Error Document} {input : Input} {err : Error}
    (failed : build input = .error err) :
    Assets.replaceDocument original build input = (original, .error err) :=
  Assets.replace_failure failed

example {Document Input Error : Type} {original candidate : Document}
    {build : Input → Except Error Document} {input : Input}
    (built : build input = .ok candidate) :
    Assets.replaceDocument original build input = (candidate, .ok ()) :=
  Assets.replace_success built

open Lean in
run_cmd do
  let env ← getEnv
  let some idx := env.getModuleIdx? `Assets | throwError "missing Assets proof module"
  let names := env.header.moduleData[idx.toNat]!.constNames
  if names.isEmpty then throwError "no Assets declarations to audit"
  for name in names do
    for dep in ← collectAxioms name do
      unless dep == ``propext do
        throwError "{name} depends on unapproved axiom {dep}"
