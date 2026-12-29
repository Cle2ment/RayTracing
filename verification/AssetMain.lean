import Assets

/-- Batch oracle: one line of three decimal natural numbers `base count local` per query. -/
def main : IO Unit := do
  let input ← IO.getStdin
  repeat
    let line ← input.getLine
    if line.isEmpty then break
    let fields := (line.split Char.isWhitespace).toList.filter (!·.isEmpty)
    let result := do
      let parsed := fields.mapM fun (field : String.Slice) =>
        if field.all Char.isDigit then field.toNat? else none
      let some [base, count, localIdx] := parsed | none
      Assets.rebase base count localIdx
    match result with
    | some index => IO.println index
    | none => IO.println "invalid"
