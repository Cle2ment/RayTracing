import SceneDsl

/- Input: one decimal side per line. Output: invalid, or a header
   (objects meshes materials) followed by rows (id mesh material 2*x 2*y 2*z).
   Rust assigns 1-based IDs to the root nodes and emits them in ID order. -/
def main : IO Unit := do
  let input ← IO.getStdin
  let output ← IO.getStdout
  repeat
    let line ← input.getLine
    if line.isEmpty then break
    let arg := (line.dropSuffix "\n").dropSuffix "\r"
    if let some (side, count) := (do
      if !arg.all Char.isDigit then none else
        let side ← arg.toNat?
        let count ← SceneDsl.countFor side
        some (side, count)) then
      output.putStrLn s!"{count} 1 1"
      for index in [:count] do
        let (x, y) := SceneDsl.coordinates side index
        output.putStrLn s!"{index + 1} 0 0 {x} {y} 0"
    else
      output.putStrLn "invalid"
