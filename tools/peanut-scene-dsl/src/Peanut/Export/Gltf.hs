{-# LANGUAGE OverloadedStrings #-}

module Peanut.Export.Gltf (encodeGlb) where

import Control.Monad (when)
import Data.ByteString.Builder
  ( Builder,
    floatLE,
    intDec,
    string8,
    toLazyByteString,
    word32LE,
  )
import qualified Data.ByteString.Lazy as BL
import Data.List (intersperse, mapAccumL)
import qualified Data.Map.Strict as Map
import qualified Data.Set as Set
import Peanut.Geometry (Geometry (..), Shape, Vec3 (..), geometry)
import Peanut.Scene

-- Only fixed ASCII keys and literals enter the JSON. Scene inputs are numbers.
array :: [Builder] -> Builder
array [] = "[]"
array (x : xs) = "[" <> x <> foldMap ("," <>) xs <> "]"

number :: Float -> Builder
number = string8 . show

vector :: Vec3 -> Builder
vector (Vec3 x y z) = array (map number [x, y, z])

type Fields = [(Builder, Builder)]

object :: Fields -> Builder
object fields = "{" <> mconcat (intersperse "," (map pair fields)) <> "}"
  where
    pair (key, value) = "\"" <> key <> "\":" <> value

materialJson :: Material -> Builder
materialJson mat =
  let LinearRGB r g b = baseColor mat
      LinearRGB er eg eb = emission mat
      pbr =
        object
          [ ("baseColorFactor", array (map number [r, g, b, 1])),
            ("metallicFactor", number (metallic mat)),
            ("roughnessFactor", number (roughness mat))
          ]
   in object [("pbrMetallicRoughness", pbr), ("emissiveFactor", vector (Vec3 er eg eb))]

nodeJson :: Int -> Object -> Builder
nodeJson mesh obj =
  let s = size obj
      rotation = case facing obj of
        PositiveZ -> []
        NegativeZ -> [("rotation", "[0,1,0,0]")]
   in object $
        [ ("mesh", intDec mesh),
          ("translation", vector (center obj)),
          ("scale", vector (Vec3 s s s))
        ]
          ++ rotation

meshJson :: Int -> Int -> Builder
meshJson first material =
  let attrs = object [("POSITION", intDec first), ("NORMAL", intDec (first + 1))]
      primitive =
        object
          [ ("attributes", attrs),
            ("indices", intDec (first + 2)),
            ("material", intDec material)
          ]
   in object [("primitives", array [primitive])]

-- Three tightly packed, four-byte aligned views per distinct shape. glTF
-- binds materials to primitives, so material variants can share accessors.
data Stream = Stream BL.ByteString Fields

streams :: Shape -> [Stream]
streams shapeId =
  [ vectors ps [("min", bound minimum), ("max", bound maximum)],
    vectors (normals geo) [],
    Stream
      (toLazyByteString (foldMap (word32LE . fromIntegral) ix))
      [("componentType", "5125"), ("type", "\"SCALAR\""), ("count", intDec (length ix))]
  ]
  where
    geo = geometry shapeId
    ps = positions geo
    ix = indices geo
    vertex (Vec3 x y z) = floatLE x <> floatLE y <> floatLE z
    vectors vs extra =
      Stream (toLazyByteString (foldMap vertex vs)) $
        [("componentType", "5126"), ("type", "\"VEC3\""), ("count", intDec (length vs))] ++ extra
    bound f =
      vector
        ( Vec3
            (f [x | Vec3 x _ _ <- ps])
            (f [y | Vec3 _ y _ <- ps])
            (f [z | Vec3 _ _ z <- ps])
        )

bufferView :: Int -> Stream -> (Int, Builder)
bufferView offset (Stream bytes _) =
  let len = fromIntegral (BL.length bytes)
   in (offset + len, object [("buffer", "0"), ("byteOffset", intDec offset), ("byteLength", intDec len)])

accessor :: Int -> Stream -> Builder
accessor i (Stream _ fields) = object (("bufferView", intDec i) : fields)

-- Ordered tables give deterministic IDs without changing node order.
table :: (Ord a) => [a] -> ([a], a -> Int)
table items =
  let keys = Set.toAscList (Set.fromList items)
      ids = Map.fromDistinctAscList (zip keys [0 ..])
   in (keys, (ids Map.!))

encodeGlb :: Scene -> Either String BL.ByteString
encodeGlb scene = do
  objects <- validate scene
  let key obj = (shape obj, surface obj)
      (meshes, meshId) = table (map key objects)
      (materials, materialId) = table (map surface objects)
      (shapes, shapeId) = table (map shape objects)
  when (length meshes > 65536) $ Left "too many distinct meshes"
  let buffers = concatMap streams shapes
      (byteCount, views) = mapAccumL bufferView 0 buffers
      mesh (s, mat) = meshJson (3 * shapeId s) (materialId mat)
      node obj = nodeJson (meshId (key obj)) obj
      roots = array (map intDec [0 .. length objects - 1])
      json =
        object
          [ ("asset", "{\"version\":\"2.0\",\"generator\":\"peanut-scene-dsl\"}"),
            ("scene", "0"),
            ("scenes", array [object [("nodes", roots)]]),
            ("nodes", array (map node objects)),
            ("meshes", array (map mesh meshes)),
            ("materials", array (map materialJson materials)),
            ("accessors", array (zipWith accessor [0 ..] buffers)),
            ("bufferViews", array views),
            ("buffers", array [object [("byteLength", intDec byteCount)]])
          ]
  pure (glb (toLazyByteString json) (mconcat [b | Stream b _ <- buffers]))

glb :: BL.ByteString -> BL.ByteString -> BL.ByteString
glb json bin =
  let padded = json <> BL.replicate ((-BL.length json) `mod` 4) 0x20
      len n = toLazyByteString (word32LE (fromIntegral n))
      total = 12 + 8 + BL.length padded + 8 + BL.length bin
   in "glTF"
        <> len (2 :: Int)
        <> len total
        <> len (BL.length padded)
        <> "JSON"
        <> padded
        <> len (BL.length bin)
        <> "BIN\0"
        <> bin
