import Interop

/-- Batch oracle: `state event doc rev requestedDoc requestedRev` → `next accepted`.
The two columns are independent; a rejected transition encodes `none` as 8. -/
def main : IO Unit := do
  let input ← IO.getStdin
  repeat
    let line ← input.getLine
    if line.isEmpty then break
    let fields := (line.split Char.isWhitespace).toList.filter (!·.isEmpty)
    let result := do
      let parsed := fields.mapM fun (field : String.Slice) =>
        if field.all Char.isDigit then field.toNat? else none
      let some [state, event, doc, rev, requestedDoc, requestedRev] := parsed | none
      let next := (Interop.transition state event).getD 8
      let accepted : Nat := if Interop.acceptFrame doc rev requestedDoc requestedRev then 1 else 0
      some s!"{next} {accepted}"
    IO.println (result.getD "invalid")
