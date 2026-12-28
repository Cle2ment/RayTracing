import Transport

/-- Batch oracle: one line of decimal natural numbers `a b p q f m` per query. -/
def main : IO Unit := do
  let input ← IO.getStdin
  repeat
    let line ← input.getLine
    if line.isEmpty then break
    let fields := (line.split Char.isWhitespace).toList.filter (!·.isEmpty)
    let result := do
      let parsed := fields.mapM fun (field : String.Slice) =>
        if field.all Char.isDigit then field.toNat? else none
      let some [a, b, p, q, f, m] := parsed | none
      if 0 < a + b ∧ 0 < p ∧ p ≤ q ∧ f ≤ q ∧ m ≤ q then
        let (pa, pb, pd) := Transport.power a b
        let (rn, rd) := Transport.roulette a p q
        let (sn, sd) := Transport.schlick f m q
        let (pairSum, pairCount) := Transport.average [a, b]
        let (an, ad) := Transport.average [a, b, p, q, f, m]
        some s!"{pa} {pb} {pd} {rn} {rd} {sn} {sd} {an} {ad} {pairSum} {pairCount}"
      else none
    IO.println (result.getD "invalid")
