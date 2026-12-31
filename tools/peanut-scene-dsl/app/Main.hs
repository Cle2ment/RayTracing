module Main (main) where

import Control.Monad (unless, when)
import qualified Data.ByteString.Lazy as BL
import Data.Char (isDigit, toLower)
import Peanut.Export.Gltf (encodeGlb)
import Peanut.Presets (areaLight, instancing, materialGrid, sphereGrid)
import Peanut.Scene (Scene)
import System.Directory (doesPathExist)
import System.Environment (getArgs)
import System.Exit (die)
import System.FilePath (takeExtension)
import Text.Read (readMaybe)

usage :: String
usage =
  unlines
    [ "Usage: peanut-scene-dsl (material-grid|area-light|instancing) NEW.glb",
      "       peanut-scene-dsl sphere-grid NEW.glb [SIDE]   (1..128, default 10)"
    ]

preset :: String -> [String] -> Either String Scene
preset "material-grid" [] = Right materialGrid
preset "area-light" [] = Right areaLight
preset "instancing" [] = Right instancing
preset "sphere-grid" [] = sphereGrid 10
preset "sphere-grid" [arg]
  | all isDigit arg,
    Just n <- readMaybe arg :: Maybe Integer,
    n >= 1,
    n <= 128 =
      sphereGrid (fromInteger n)
  | otherwise = Left "sphere-grid: expected decimal SIDE in 1..128"
preset _ _ = Left usage

main :: IO ()
main = do
  args <- getArgs
  case args of
    ["--help"] -> putStr usage
    name : path : rest -> do
      unless (map toLower (takeExtension path) == ".glb") $
        die "expected a .glb output path"
      bytes <- either die pure (preset name rest >>= encodeGlb)
      exists <- doesPathExist path
      when exists $ die ("output already exists: " ++ path)
      BL.writeFile path bytes
    _ -> die usage
