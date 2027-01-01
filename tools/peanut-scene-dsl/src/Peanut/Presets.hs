module Peanut.Presets (materialGrid, areaLight, instancing, sphereGrid, lightGrid) where

import Peanut.Geometry (Vec3 (..))
import Peanut.Scene

black :: LinearRGB
black = LinearRGB 0 0 0

matte :: Material
matte = Material (LinearRGB 0.75 0.75 0.75) 0 0.8 black

emitter :: Material
emitter = Material black 0 1 (LinearRGB 1 0.85 0.65)

-- Row-major, with the lower-left object first.
grid :: Int -> Float -> (Int -> Int -> Scene) -> Scene
grid side z object =
  mconcat
    [ translate (Vec3 (coord x) (coord y) z) (object x y)
    | y <- [0 .. side - 1],
      x <- [0 .. side - 1]
    ]
  where
    coord i = fromIntegral i - fromIntegral (side - 1) / 2

materialGrid :: Scene
materialGrid = grid 5 0 $ \x y ->
  sphere 0.4 matte {metallic = fromIntegral x / 4, roughness = fromIntegral y / 4}

sphereGrid :: Int -> Either String Scene
sphereGrid side = boundedGrid "sphere-grid" side (grid side 0 (\_ _ -> sphere 0.4 matte))

lightGrid :: Int -> Either String Scene
lightGrid side =
  boundedGrid "light-grid" side $
    panel PositiveZ (fromIntegral side) matte
      <> grid side 1.5 (\_ _ -> panel NegativeZ 0.25 emitter)

boundedGrid :: String -> Int -> Scene -> Either String Scene
boundedGrid name side scene
  | side < 1 || side > 128 = Left (name ++ ": SIDE must be between 1 and 128")
  | otherwise = Right scene

areaLight :: Scene
areaLight =
  mconcat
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
