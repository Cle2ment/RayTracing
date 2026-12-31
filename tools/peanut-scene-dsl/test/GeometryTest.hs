module GeometryTest (checkGeometry) where

import Control.Monad (unless)
import Data.Bifunctor (bimap)
import qualified Data.Map.Strict as Map
import qualified Data.Set as Set
import Peanut.Geometry (Geometry (..), Shape (..), Vec3 (..), geometry)

checkGeometry :: IO ()
checkGeometry = mapM_ checkShape [minBound .. maxBound]

checkShape :: Shape -> IO ()
checkShape shape = do
  let mesh = geometry shape
      ps = positions mesh
      ns = normals mesh
      is = indices mesh
      faces = triangles is
  check
    "index buffer is nonempty and contains whole triangles"
    (not (null is) && length is `mod` 3 == 0)
  check "all vertex indices are in range" (all (\i -> i >= 0 && i < length ps) is)
  check "all vertices are used" (Set.size (Set.fromList is) == length ps)
  check "positions are shared, not duplicated" (Set.size (Set.fromList ps) == length ps)
  check "one unit normal per vertex" (length ns == length ps && all unit ns)
  mapM_ (checkFace check ps ns) faces
  case shape of
    Panel -> do
      let corners = Set.fromList [Vec3 x y 0 | x <- [-0.5, 0.5], y <- [-0.5, 0.5]]
          edges = edgeCounts faces
          reversed (a, b) = (b, a)
          boundary = Map.keysSet (Map.difference edges (Map.mapKeys reversed edges))
          cornerEdges =
            Set.fromList
              [ (Vec3 (-0.5) (-0.5) 0, Vec3 0.5 (-0.5) 0),
                (Vec3 0.5 (-0.5) 0, Vec3 0.5 0.5 0),
                (Vec3 0.5 0.5 0, Vec3 (-0.5) 0.5 0),
                (Vec3 (-0.5) 0.5 0, Vec3 (-0.5) (-0.5) 0)
              ]
      check "panel corners and two faces" (Set.fromList ps == corners && length faces == 2)
      check "panel normals point along +Z" (all (== Vec3 0 0 1) ns)
      check
        "panel boundary follows the square counterclockwise"
        (Set.map (bimap (ps !!) (ps !!)) boundary == cornerEdges)
    Sphere -> do
      let edges = edgeCounts faces
          poles =
            [ Vec3 1 0 0,
              Vec3 (-1) 0 0,
              Vec3 0 1 0,
              Vec3 0 (-1) 0,
              Vec3 0 0 1,
              Vec3 0 0 (-1)
            ]
      check
        "sphere has unit radius and reaches all axis extrema"
        (all unit ps && all (`elem` ps) poles)
      check
        "sphere normals point radially outward"
        (and (zipWith (\p n -> dot p n > 1 - tolerance) ps ns))
      check
        "every sphere edge is shared by two oppositely wound faces"
        ( all
            (\((a, b), count) -> count == 1 && Map.lookup (b, a) edges == Just 1)
            (Map.toList edges)
        )
  where
    check label condition = unless condition (fail (show shape ++ ": " ++ label))

triangles :: [Int] -> [(Int, Int, Int)]
triangles (a : b : c : rest) = (a, b, c) : triangles rest
triangles _ = []

edgeCounts :: [(Int, Int, Int)] -> Map.Map (Int, Int) Int
edgeCounts faces =
  Map.fromListWith (+) [(edge, 1) | (a, b, c) <- faces, edge <- [(a, b), (b, c), (c, a)]]

checkFace :: (String -> Bool -> IO ()) -> [Vec3] -> [Vec3] -> (Int, Int, Int) -> IO ()
checkFace check ps ns face@(a, b, c) = do
  let origin = ps !! a
      faceNormal = cross (subtractVec (ps !! b) origin) (subtractVec (ps !! c) origin)
  check ("nondegenerate triangle " ++ show face) (dot faceNormal faceNormal > 0)
  check
    ("triangle agrees with vertex normals " ++ show face)
    (all (\i -> dot faceNormal (ns !! i) > 0) [a, b, c])

tolerance :: Float
tolerance = 1e-5

unit :: Vec3 -> Bool
unit v = abs (dot v v - 1) < tolerance

subtractVec :: Vec3 -> Vec3 -> Vec3
subtractVec (Vec3 ax ay az) (Vec3 bx by bz) = Vec3 (ax - bx) (ay - by) (az - bz)

dot :: Vec3 -> Vec3 -> Float
dot (Vec3 ax ay az) (Vec3 bx by bz) = ax * bx + ay * by + az * bz

cross :: Vec3 -> Vec3 -> Vec3
cross (Vec3 ax ay az) (Vec3 bx by bz) =
  Vec3 (ay * bz - az * by) (az * bx - ax * bz) (ax * by - ay * bx)
