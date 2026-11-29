"""
Formato delle tile dei materiali (.gmt), con un indice per livello e il manifest.

Una tile dei materiali dice, pixel per pixel, di che cosa e' fatto il suolo
(matclasses.py): e' quello che leggono i sensori (infrarosso, visori notturni,
radar) e le risposte che vogliono un materiale (HAT/HOT di CIGI).

    header   32 byte: "GWMT", versione, flag, livello, x, y, raster (256),
             materiale (se la tile e' uniforme), byte del payload, riservato
    payload  zlib di raster x raster byte: il materiale; righe dal NORD,
             colonne dall'OVEST, come le quote e le immagini

UNA PIRAMIDE, MA BUCATA. Lo strato va dal livello 14 (pixel da ~4,7 m: le
strade si vedono) al livello 8 (~80 km di lato). Un livello si fa dal piu'
fine, 2 x 2 pixel -> 1, con il materiale piu' frequente (a parita', quello che
un sensore nota di piu': matclasses.PRIORITY). Una tile UNIFORME (tutta mare,
tutta bosco) NON si scrive: nella madre il suo quarto ha lo stesso materiale
(il piu' frequente di quattro pixel uguali e' quello). Il runtime cerca la
tile piu' fine che c'e' sopra il punto. Cosi' il mare aperto attorno
all'Italia costa qualche decina di tile, non un milione.
"""

from __future__ import annotations

import json
import os
import struct
import zlib
from dataclasses import dataclass

import numpy as np

from . import matclasses, tiling

TILE_EXTENSION = ".gmt"
MAGIC = b"GWMT"
FORMAT_VERSION = 1
HEADER = struct.Struct("<4sHHIIIHHII")           # 32 byte
RASTER = 256

#: Flag della tile (header e indice): stessi valori di MaterialTileFormat.h.
TILE_UNIFORM = 1 << 0          # tutti i pixel hanno lo stesso materiale (nell'header)
TILE_WATER = 1 << 1            # c'e' acqua (mare o acque interne)
TILE_ROADS = 1 << 2            # c'e' asfalto, cemento, sterrato o massicciata
TILE_ROOFS = 1 << 3            # ci sono tetti

INDEX_MAGIC = b"GWMI"
INDEX_VERSION = 1
INDEX_HEADER = struct.Struct("<4sHHII")          # magic, versione, riservato, livello, numero
INDEX_RECORD = struct.Struct("<IIHHI")           # x, y, flag, materiale se uniforme, byte del file
INDEX_FILENAME = "index.bin"
MANIFEST_FILENAME = "manifest.json"

_ROAD_IDS = tuple(matclasses.BY_NAME[name].id for name in ("Asphalt", "Concrete", "Unpaved", "Ballast"))
_ROOF_IDS = tuple(matclasses.BY_NAME[name].id for name in ("RoofTiles", "RoofFlat", "RoofMetal"))


@dataclass
class MaterialTile:
    level: int
    x: int
    y: int
    materials: np.ndarray     # uint8 (RASTER, RASTER), riga 0 = nord

    @property
    def uniform(self) -> int | None:
        """Il materiale, se la tile e' tutta uguale; altrimenti None."""
        first = int(self.materials.flat[0])
        return first if not np.any(self.materials != first) else None


@dataclass
class MaterialTileEntry:
    x: int
    y: int
    flags: int
    uniform: int
    size: int


def tile_flags(materials: np.ndarray) -> int:
    flags = 0
    first = int(materials.flat[0])
    if not np.any(materials != first):
        flags |= TILE_UNIFORM
    present = np.bincount(materials.ravel(), minlength=256) > 0
    if present[list(matclasses.WATER)].any():
        flags |= TILE_WATER
    if present[list(_ROAD_IDS)].any():
        flags |= TILE_ROADS
    if present[list(_ROOF_IDS)].any():
        flags |= TILE_ROOFS
    return flags


def tile_path(root: str, level: int, x: int, y: int) -> str:
    return os.path.join(root, str(level), str(x), f"{y}{TILE_EXTENSION}")


def encode_tile(tile: MaterialTile) -> bytes:
    materials = np.ascontiguousarray(tile.materials, dtype=np.uint8)
    if materials.shape != (RASTER, RASTER):
        raise ValueError(f"materiali {materials.shape}, attesi ({RASTER}, {RASTER})")
    if int(materials.max()) >= matclasses.COUNT:
        raise ValueError(f"materiale {int(materials.max())} sconosciuto")
    flags = tile_flags(materials)
    uniform = int(materials.flat[0]) if flags & TILE_UNIFORM else 0
    payload = zlib.compress(materials.tobytes(), 6)
    header = HEADER.pack(MAGIC, FORMAT_VERSION, flags, tile.level, tile.x, tile.y, RASTER, uniform, len(payload), 0)
    return header + payload


def decode_header(blob: bytes) -> tuple[int, int, int, int, int, int]:
    """(flag, livello, x, y, materiale uniforme, byte del payload); solleva ValueError se non va."""
    if len(blob) < HEADER.size:
        raise ValueError("file troppo corto per l'header")
    magic, version, flags, level, x, y, raster, uniform, payload_bytes, _ = HEADER.unpack_from(blob)
    if magic != MAGIC:
        raise ValueError("non e' una tile dei materiali")
    if version != FORMAT_VERSION or raster != RASTER:
        raise ValueError(f"versione {version} o raster {raster} non supportati")
    if len(blob) != HEADER.size + payload_bytes:
        raise ValueError("dimensione incoerente con l'header (troncato?)")
    return flags, level, x, y, uniform, payload_bytes


def decode_tile(blob: bytes) -> MaterialTile:
    flags, level, x, y, uniform, _ = decode_header(blob)
    plain = zlib.decompress(blob[HEADER.size:])
    if len(plain) != RASTER * RASTER:
        raise ValueError(f"payload di {len(plain)} byte, attesi {RASTER * RASTER}")
    materials = np.frombuffer(plain, dtype=np.uint8).reshape(RASTER, RASTER).copy()
    if tile_flags(materials) != flags or (flags & TILE_UNIFORM and int(materials.flat[0]) != uniform):
        raise ValueError("i flag dell'header non corrispondono ai pixel")
    return MaterialTile(level, x, y, materials)


def write_tile_atomic(path: str, blob: bytes) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    temporary = f"{path}.tmp"
    with open(temporary, "wb") as handle:
        handle.write(blob)
    os.replace(temporary, path)


def read_tile(path: str) -> MaterialTile:
    with open(path, "rb") as handle:
        return decode_tile(handle.read())


# --- L'indice di un livello ----------------------------------------------------------

def encode_index(level: int, entries: list[MaterialTileEntry]) -> bytes:
    entries = sorted(entries, key=lambda entry: (entry.y, entry.x))
    blob = INDEX_HEADER.pack(INDEX_MAGIC, INDEX_VERSION, 0, level, len(entries))
    return blob + b"".join(INDEX_RECORD.pack(entry.x, entry.y, entry.flags, entry.uniform, entry.size)
                           for entry in entries)


def write_index(root: str, level: int, entries: list[MaterialTileEntry]) -> str:
    path = os.path.join(root, str(level), INDEX_FILENAME)
    write_tile_atomic(path, encode_index(level, entries))
    return path


def read_index(root: str, level: int) -> list[MaterialTileEntry]:
    with open(os.path.join(root, str(level), INDEX_FILENAME), "rb") as handle:
        blob = handle.read()
    magic, version, _, stored_level, count = INDEX_HEADER.unpack_from(blob)
    if magic != INDEX_MAGIC or version != INDEX_VERSION or stored_level != level:
        raise ValueError(f"indice del livello {level} non valido")
    if len(blob) != INDEX_HEADER.size + count * INDEX_RECORD.size:
        raise ValueError(f"indice del livello {level}: dimensione incoerente")
    return [MaterialTileEntry(*INDEX_RECORD.unpack_from(blob, INDEX_HEADER.size + i * INDEX_RECORD.size))
            for i in range(count)]


# --- Il manifest -------------------------------------------------------------------------

def material_table() -> list[dict]:
    """La tabella dei materiali, per gli strumenti che non leggono il C++."""
    return [{"id": m.id, "name": m.name, "description": m.description, "emissivity": m.emissivity,
             "albedo": m.albedo, "nir": m.nir, "conductivity": m.conductivity, "density": m.density,
             "heatCapacity": m.heat_capacity, "layerM": m.layer_m, "evaporation": m.evaporation,
             "radarDb": m.radar_db, "thermalInertia": round(m.thermal_inertia, 1)}
            for m in matclasses.MATERIALS]


def build_manifest(*, dataset_name: str, bbox: tuple[float, float, float, float], levels: list[dict],
                   cover: dict, sources: dict, pipeline_version: str) -> dict:
    west, south, east, north = bbox
    return {
        "formatVersion": 1,
        "generator": f"geoworld-pipeline {pipeline_version}",
        "datasetName": dataset_name,
        "datasetKind": "materials",
        "content": "materiali del suolo per i sensori: infrarosso, vicino infrarosso, radar",
        "tilingScheme": {"type": "geodetic-wgs84", "crs": "EPSG:4326",
                         "level0TilesX": tiling.tiles_x(0), "level0TilesY": tiling.tiles_y(0)},
        "tileFormat": {"extension": TILE_EXTENSION, "path": "<level>/<x>/<y>" + TILE_EXTENSION,
                       "headerBytes": HEADER.size, "raster": RASTER, "compression": "zlib",
                       "rowOrder": "riga 0 = nord", "columnOrder": "colonna 0 = ovest"},
        "pyramid": "la tile piu' fine che esiste sopra un punto: le uniformi (sotto il livello dei blocchi) non si scrivono",
        "rulesVersion": matclasses.RULES_VERSION,
        "materials": material_table(),
        "cover": cover,
        "boundingBox": {"west": west, "south": south, "east": east, "north": north},
        "minLevel": min(item["level"] for item in levels) if levels else 0,
        "maxLevel": max(item["level"] for item in levels) if levels else 0,
        "levels": levels,
        "levelIndex": {"path": "<level>/" + INDEX_FILENAME, "magic": INDEX_MAGIC.decode("ascii"),
                       "recordBytes": INDEX_RECORD.size,
                       "fields": ["uint32 x", "uint32 y", "uint16 flags", "uint16 materiale se uniforme",
                                  "uint32 byte del file"],
                       "sortedBy": "(y, x)"},
        "sources": sources,
    }


def write_manifest(root: str, manifest: dict) -> str:
    path = os.path.join(root, MANIFEST_FILENAME)
    os.makedirs(root, exist_ok=True)
    temporary = f"{path}.tmp"
    with open(temporary, "w", encoding="utf-8") as handle:
        json.dump(manifest, handle, indent=2, ensure_ascii=False)
    os.replace(temporary, path)
    return path


def read_manifest(root: str) -> dict:
    with open(os.path.join(root, MANIFEST_FILENAME), "r", encoding="utf-8") as handle:
        return json.load(handle)


# --- La fixture dei test C++ ------------------------------------------------------------

def fixture_tile() -> MaterialTile:
    """Una tile di Torino (14/17083/4089): un fiume, una strada, un tetto, il resto prato e bosco."""
    materials = np.full((RASTER, RASTER), matclasses.BY_NAME["Grass"].id, dtype=np.uint8)
    materials[:, :96] = matclasses.BY_NAME["Forest"].id
    materials[100:120, :] = matclasses.BY_NAME["FreshWater"].id
    materials[:, 200:203] = matclasses.BY_NAME["Asphalt"].id
    materials[30:50, 150:180] = matclasses.BY_NAME["RoofTiles"].id
    materials[0, 0] = matclasses.BY_NAME["Rock"].id
    return MaterialTile(14, 17083, 4089, materials)


def fixture_bytes() -> bytes:
    return encode_tile(fixture_tile())
