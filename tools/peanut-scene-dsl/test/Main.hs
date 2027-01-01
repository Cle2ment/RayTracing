module Main (main) where

import Control.Monad (unless)
import qualified Data.ByteString.Lazy as BL
import Data.Either (isLeft)
import GeometryTest (checkGeometry)
import Peanut.Export.Gltf (encodeGlb)
import Peanut.Geometry (Shape (Panel), Vec3 (..))
import Peanut.Presets (areaLight, instancing, lightGrid, materialGrid, sphereGrid)
import Peanut.Scene
import System.Exit (die)

check :: String -> Bool -> IO ()
check label ok = unless ok (die label)

main :: IO ()
main = do
  checkGeometry
  let white = LinearRGB 1 1 1
      mat = Material white 0 1 (LinearRGB 0 0 0)
      ball = sphere 1 mat
      origin = Vec3 0 0 0
      offset = Vec3 1 2 3
      reject label = check label . isLeft . encodeGlb
  check "translation composes and preserves traversal order" $
    fmap (map center) (validate (translate offset (ball <> translate offset ball) <> ball))
      == Right [offset, Vec3 2 4 6, origin]
  check "empty groups preserve their neighbours" (validate (mconcat [mempty, ball, mempty]) == validate ball)
  reject "empty" mempty
  reject "negative radius" (sphere (-1) mat)
  reject "zero panel width" (panel PositiveZ 0 mat)
  reject "infinite translation" (translate (Vec3 0 (1 / 0) 0) ball)
  reject "invalid metallic" (sphere 1 mat {metallic = -0.1})
  reject "invalid roughness" (sphere 1 mat {roughness = 1.1})
  reject "NaN base color" (sphere 1 mat {baseColor = LinearRGB 0 (0 / 0) 0})
  reject "invalid emission" (sphere 1 mat {emission = LinearRGB 0 0 2})
  check "invalid grid bounds" (all (isLeft . sphereGrid) [-1, 0, 129, maxBound])
  check "maximum grid" (fmap length (sphereGrid 128 >>= validate) == Right 16384)
  check "minimum grid" (fmap (map center) (sphereGrid 1 >>= validate) == Right [origin])
  -- Each built-in scene must encode without any external files or GPU.
  mapM_ checkGlb [materialGrid, areaLight, instancing]
  checkLightGrid

checkLightGrid :: IO ()
checkLightGrid = do
  check "invalid light grid bounds" (all (isLeft . lightGrid) [-1, 0, 129, maxBound])
  check "maximum light grid" (fmap length (lightGrid 128 >>= validate) == Right 16385)
  let origin = Vec3 0 0 0
      matte = Material (LinearRGB 0.75 0.75 0.75) 0 0.8 (LinearRGB 0 0 0)
      emitter = Material (LinearRGB 0 0 0) 0 1 (LinearRGB 1 0.85 0.65)
      receiver side = Object Panel matte origin side PositiveZ
      light x y = Object Panel emitter (Vec3 x y 1.5) 0.25 NegativeZ
  check "minimum light grid" $
    (lightGrid 1 >>= validate) == Right [receiver 1, light 0 0]
  check "light grid receiver and row-major emitters" $
    (lightGrid 2 >>= validate)
      == Right [receiver 2, light (-0.5) (-0.5), light 0.5 (-0.5), light (-0.5) 0.5, light 0.5 0.5]
  scene <- either die pure (lightGrid 10)
  checkGlb scene

checkGlb :: Scene -> IO ()
checkGlb scene = do
  bytes <- either die pure (encodeGlb scene)
  check "binary glTF v2 header" $
    BL.take 8 bytes == BL.pack [103, 108, 84, 70, 2, 0, 0, 0]
  check "GLB alignment" (BL.length bytes `mod` 4 == 0)
