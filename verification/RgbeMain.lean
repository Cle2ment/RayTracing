import Rgbe

private def run (line : String) : Option String := do
  let [w, x, c] := line.trimAscii.toString.splitOn " " | none
  let (source, destinations) ← Rgbe.mutation (← w.toNat?) (← x.toNat?) (← c.toNat?)
  return String.intercalate " " ((source :: destinations).map toString)

def main : IO Unit := do
  let stdin ← IO.getStdin
  let stdout ← IO.getStdout
  repeat
    let line ← stdin.getLine
    if line.isEmpty then break
    stdout.putStrLn ((run line).getD "invalid")
