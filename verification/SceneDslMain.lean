import SceneDsl

/- Input: one decimal side for sphere-grid or "lights N" for light-grid.
   Output: invalid, or a header
   (objects meshes materials) followed by rows (id mesh material 2*x 2*y 2*z).
   Rust assigns 1-based IDs to the root nodes and emits them in ID order. -/
def main : IO Unit := do
  let input ← IO.getStdin
  let output ← IO.getStdout
  repeat
    let line ← input.getLine
    if line.isEmpty then break
    let arg := (line.dropSuffix "\n").dropSuffix "\r"
    let lights := arg.dropPrefix? "lights "
    let digits := lights.getD arg
    if let some (side, count) := (do
      if !digits.all Char.isDigit then none else
        let side ← digits.toNat?
        let count ← SceneDsl.countFor side
        some (side, count)) then
      if lights.isSome then
        let rows := SceneDsl.lightGridInstances side count
        output.putStrLn s!"{rows.length} 2 2"
        for row in rows do
          output.putStrLn s!"{row.id} {row.mesh} {row.material} {row.x2} {row.y2} {row.z2}"
      else
        output.putStrLn s!"{count} 1 1"
        for index in [:count] do
          let (x, y) := SceneDsl.coordinates side index
          output.putStrLn s!"{index + 1} 0 0 {x} {y} 0"
    else
      output.putStrLn "invalid"
