import Project

private def parseIds : Nat → List Nat → Option (List Project.Identity × List Nat)
  | 0, fields => some ([], fields)
  | n + 1, id :: source :: parent :: fields => do
    let (ids, rest) ← parseIds n fields
    some (⟨id, source, parent⟩ :: ids, rest)
  | _, _ => none

private def query (mode : String) (fields : List Nat) : Option (List Nat) := do
  match mode, fields with
  | "a", version :: resources :: ni :: ns :: ids =>
    if version ≥ 2^32 ∨ resources > 1 then none else
      let (imported, rest) ← parseIds ni ids
      let (saved, []) ← parseIds ns rest | none
      if (imported ++ saved).all (fun x => decide (Project.Fits x)) then
        some [if Project.accept version imported saved (resources == 1) then 1 else 0]
      else none
  | "e", [id, source, parent] =>
    let x : Project.Identity := ⟨id, source, parent⟩
    if Project.Fits x then some (Project.encode x) else none
  | "d", bytes =>
    if bytes.length = 24 && bytes.all (fun byte => decide (byte < 256)) then
      let x := Project.decode bytes
      some [x.id, x.source, x.parent]
    else none
  | _, _ => none

/-- Decimal batch oracle: `a version resources ni ns imported... saved...`
checks identities; `e id source parent` encodes; `d` takes 24 bytes and decodes. -/
def main : IO Unit := do
  let input ← IO.getStdin
  repeat
    let line ← input.getLine
    if line.isEmpty then break
    let fields := (line.split Char.isWhitespace).toList.filter (!·.isEmpty)
    let result := do
      let mode :: rest := fields | none
      let values ← rest.mapM fun (field : String.Slice) =>
        if field.all Char.isDigit then field.toNat? else none
      let output ← query mode.toString values
      some (String.intercalate " " (output.map toString))
    IO.println (result.getD "invalid")
