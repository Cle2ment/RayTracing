module Peanut.Scene
  ( Scene,
    LinearRGB (..),
    Material (..),
    Facing (..),
    Object (..),
    sphere,
    panel,
    translate,
    validate,
  )
where

import Control.Monad (unless, when)
import Peanut.Geometry (Shape (..), Vec3 (..))

-- RGB factors in core glTF are linear, not display-encoded byte values.
data LinearRGB = LinearRGB Float Float Float deriving (Eq, Ord, Show)

data Material = Material
  { baseColor :: LinearRGB,
    metallic :: Float,
    roughness :: Float,
    emission :: LinearRGB
  }
  deriving (Eq, Ord, Show)

data Facing = PositiveZ | NegativeZ deriving (Eq, Show)

data Object = Object
  { shape :: Shape,
    surface :: Material,
    center :: Vec3,
    size :: Float,
    facing :: Facing
  }
  deriving (Eq, Show)

-- Keep construction separate from interpretation. Order determines glTF node IDs.
newtype Scene = Scene [Object]

instance Semigroup Scene where
  Scene a <> Scene b = Scene (a ++ b)

instance Monoid Scene where
  mempty = Scene []

sphere :: Float -> Material -> Scene
sphere radius material = Scene [Object Sphere material (Vec3 0 0 0) radius PositiveZ]

panel :: Facing -> Float -> Material -> Scene
panel side width material = Scene [Object Panel material (Vec3 0 0 0) width side]

translate :: Vec3 -> Scene -> Scene
translate (Vec3 dx dy dz) (Scene objects) = Scene (map move objects)
  where
    move obj =
      let Vec3 x y z = center obj
       in obj {center = Vec3 (x + dx) (y + dy) (z + dz)}

-- Validate before comparing floats as map keys or encoding JSON numbers.
validate :: Scene -> Either String [Object]
validate (Scene objects) = do
  when (null objects) $ Left "empty scene"
  when (length objects > 1000000) $ Left "too many instances"
  mapM_ check (zip [1 :: Int ..] objects)
  pure objects
  where
    finite x = not (isNaN x || isInfinite x)
    unit x = x >= 0 && x <= 1
    rgb (LinearRGB r g b) = all unit [r, g, b]
    check (i, obj) = do
      let require ok field = unless ok $ Left ("object " ++ show i ++ ": invalid " ++ field)
          Vec3 x y z = center obj
          mat = surface obj
      require (all finite [x, y, z]) "translation"
      require (finite (size obj) && size obj > 0) "size"
      require (rgb (baseColor mat)) "base color"
      require (rgb (emission mat)) "emission"
      require (unit (metallic mat)) "metallic"
      require (unit (roughness mat)) "roughness"
