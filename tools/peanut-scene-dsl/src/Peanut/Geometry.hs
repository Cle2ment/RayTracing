module Peanut.Geometry (Vec3 (..), Shape (..), Geometry (..), geometry) where

import Data.List (mapAccumL)
import qualified Data.Map.Strict as Map

data Vec3 = Vec3 Float Float Float deriving (Eq, Ord, Show)

data Shape = Sphere | Panel deriving (Eq, Ord, Show, Enum, Bounded)

data Geometry = Geometry
  { positions :: [Vec3],
    normals :: [Vec3],
    indices :: [Int]
  }

geometry :: Shape -> Geometry
geometry Panel =
  Geometry
    [ Vec3 (-0.5) (-0.5) 0,
      Vec3 0.5 (-0.5) 0,
      Vec3 0.5 0.5 0,
      Vec3 (-0.5) 0.5 0
    ]
    (replicate 4 (Vec3 0 0 1))
    [0, 1, 2, 0, 2, 3]
geometry Sphere = Geometry vertices vertices vertexIndices
  where
    faces = iterate (concatMap subdivide) octahedron !! 3
    corners = concatMap (\(a, b, c) -> [a, b, c]) faces
    ((_, reversedVertices), vertexIndices) =
      mapAccumL indexVertex (Map.empty, []) corners
    vertices = reverse reversedVertices

type Triangle = (Vec3, Vec3, Vec3)

octahedron :: [Triangle]
octahedron =
  [face | (a, b) <- zip ring next, face <- [(top, a, b), (bottom, b, a)]]
  where
    top = Vec3 0 0 1
    bottom = Vec3 0 0 (-1)
    ring = [Vec3 1 0 0, Vec3 0 1 0, Vec3 (-1) 0 0, Vec3 0 (-1) 0]
    next = drop 1 ring ++ take 1 ring

subdivide :: Triangle -> [Triangle]
subdivide (a, b, c) =
  [(a, ab, ca), (ab, b, bc), (ca, bc, c), (ab, bc, ca)]
  where
    ab = midpoint a b
    bc = midpoint b c
    ca = midpoint c a

-- Normalizing the sum gives the unit-sphere projection of the midpoint.
midpoint :: Vec3 -> Vec3 -> Vec3
midpoint (Vec3 ax ay az) (Vec3 bx by bz) =
  Vec3 (x / len) (y / len) (z / len)
  where
    x = ax + bx
    y = ay + by
    z = az + bz
    len = sqrt (x * x + y * y + z * z)

-- Both faces of an edge normalize the same sum, so their midpoint is
-- identical even when they traverse the edge in opposite directions.
indexVertex :: (Map.Map Vec3 Int, [Vec3]) -> Vec3 -> ((Map.Map Vec3 Int, [Vec3]), Int)
indexVertex (seen, vertices) vertex =
  case Map.lookup vertex seen of
    Just index -> ((seen, vertices), index)
    Nothing -> ((Map.insert vertex index seen, vertex : vertices), index)
      where
        index = Map.size seen
