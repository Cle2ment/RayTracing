module Peanut.Presets (materialGrid, areaLight, instancing, sphereGrid) where

import Peanut.Geometry (Vec3 (..))
import Peanut.Scene

black :: LinearRGB
black = LinearRGB 0 0 0

matte :: Material
matte = Material (LinearRGB 0.75 0.75 0.75) 0 0.8 black

-- Row-major, with the lower-left sphere first. The two grids deliberately
-- differ in material count: one sweeps parameters, the other measures reuse.
grid :: Int -> (Int -> Int -> Material) -> Scene
grid side material =
  mconcat
    [ translate (Vec3 (coord x) (coord y) 0) (sphere 0.4 (material x y))
    | y <- [0 .. side - 1],
      x <- [0 .. side - 1]
    ]
  where
    coord i = fromIntegral i - fromIntegral (side - 1) / 2

materialGrid :: Scene
materialGrid = grid 5 $ \x y ->
  matte {metallic = fromIntegral x / 4, roughness = fromIntegral y / 4}

sphereGrid :: Int -> Either String Scene
sphereGrid side
  | side < 1 || side > 128 = Left "sphere-grid: SIDE must be between 1 and 128"
  | otherwise = Right (grid side (\_ _ -> matte))

areaLight :: Scene
areaLight =
  let emitter = Material black 0 1 (LinearRGB 1 0.85 0.65)
   in mconcat
        [ panel PositiveZ 4 matte,
          translate (Vec3 1.1 0.6 1.6) (panel NegativeZ 1 emitter),
          translate (Vec3 0 0 0.45) (sphere 0.4 matte)
        ]

instancing :: Scene
instancing =
  let original = sphere 0.4 matte
      copper = matte {baseColor = LinearRGB 0.95 0.64 0.54, metallic = 1}
   in translate (Vec3 (-1) 0 0) original
        <> original
        <> translate (Vec3 1 0 0) (sphere 0.4 copper)
