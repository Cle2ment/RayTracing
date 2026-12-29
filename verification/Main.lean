import PixelIndex

/-- Batch oracle: one decimal "width height count x y" query per line. -/
def main : IO Unit := do
  let input ← IO.getStdin
  repeat
    let line ← input.getLine
    if line.isEmpty then break
    let some [w, h, n, x, y] := (line.trimAscii.toString.splitOn " ").mapM String.toNat?
      | throw (IO.userError "expected five natural numbers")
    match Pixel.checked w h n x y with
    | some i => IO.println i
    | none => IO.println "invalid"
