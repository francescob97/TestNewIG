"""
Pipeline dei materiali (i sensori): dal database a tile .gmt.

COSA LEGGE
----------
Quello che il database ha gia' (vedi matclasses.py per le regole):

  - ESA WorldCover (10 m): la copertura di base. Come la vegetazione, dal
    bucket pubblico a pezzi, o da una cartella di file scaricati;
  - il TERRENO (obbligatorio): l'area, le quote e la pendenza;
  - l'ACQUA, le STRADE, gli EDIFICI: se ci sono. Senza, lo strato si fa lo
    stesso, piu' povero (niente asfalto, niente tetti, il mare solo dove
    WorldCover lo dice).

COME
----
1. A BLOCCHI (le tile del livello 10, ~20 km): ogni blocco legge WorldCover in
   una volta, al passo esatto delle tile del livello piu' fine (14: 4096 x 4096
   pixel), poi tile per tile aggiunge roccia, acqua, sabbia, strade e tetti.
2. Nel blocco si fa la piramide fino al livello del blocco (2 x 2 -> 1, il piu'
   frequente) e si scrivono le tile, tranne le uniformi (la madre dice gia'
   la stessa cosa).
3. I blocchi fatti si segnano (_work/blocks_<livello>.json, con quanti pixel
   di ogni materiale): interrotto, riparte da dove era.
4. I livelli sopra il blocco (9, 8) dalle tile scritte; poi indici e manifest.

LA CLASSIFICAZIONE E' PURA (classify): array in, array out. I test la provano
senza GDAL e senza rete; GDAL serve solo per leggere WorldCover.
"""

from __future__ import annotations

import json
import math
import os
import time
from concurrent.futures import ProcessPoolExecutor, as_completed
from dataclasses import dataclass, field
from functools import lru_cache
from typing import Callable

import numpy as np

from . import bldclasses, bldformat, matclasses, matformat, roadclasses, tileformat, tiling
from . import vectorformat, waterclasses, waterformat
from . import manifest as terrain_manifest

PIPELINE_VERSION = "1.0"

#: Il livello piu' fine: pixel da ~4,7 m (le strade di 6 m si vedono).
DEFAULT_LEVEL = 14
#: Il piu' grossolano: tile da ~80 km.
DEFAULT_MIN_LEVEL = 8
#: Quanti livelli sopra il piu' fine sta il blocco: 4 -> 16 x 16 tile, 4096 pixel di lato.
BLOCK_LEVELS = 4

RASTER = matformat.RASTER
_BUILDING_NONE = 255


# =============================================================================
#  La classificazione (pura)
# =============================================================================

@dataclass
class Road:
    material: int
    width_px: float
    points: np.ndarray          # (N, 2) float: colonna, riga (pixel della tile)


@dataclass
class Roof:
    material: int
    rings: list = field(default_factory=list)   # (N, 2) float, il primo il contorno


def pixel_size_metres(level: int, y: int) -> tuple[float, float]:
    """Il pixel di una tile (est, nord) in metri, alla latitudine del centro della tile."""
    bounds = tiling.tile_bounds(level, 0, y)
    east_per_degree, north_per_degree = tiling.metres_per_degree(0.5 * (bounds.north + bounds.south))
    span = tiling.tile_span_deg(level) / RASTER
    return span * east_per_degree, span * north_per_degree


def slope_degrees(heights: np.ndarray, pixel_east_m: float, pixel_north_m: float) -> np.ndarray:
    gradient_north, gradient_east = np.gradient(heights.astype(np.float64), pixel_north_m, pixel_east_m)
    return np.degrees(np.arctan(np.hypot(gradient_east, gradient_north)))


def dilate(mask: np.ndarray, steps: int) -> np.ndarray:
    """Allarga una maschera di `steps` pixel (8 vicini): la distanza "a scacchiera"."""
    grown = mask.copy()
    for _ in range(max(0, steps)):
        if grown.all():
            break
        shifted = grown.copy()
        shifted[1:, :] |= grown[:-1, :]
        shifted[:-1, :] |= grown[1:, :]
        shifted[:, 1:] |= grown[:, :-1]
        shifted[:, :-1] |= grown[:, 1:]
        shifted[1:, 1:] |= grown[:-1, :-1]
        shifted[1:, :-1] |= grown[:-1, 1:]
        shifted[:-1, 1:] |= grown[1:, :-1]
        shifted[:-1, :-1] |= grown[1:, 1:]
        grown = shifted
    return grown


def classify(base: np.ndarray, *, heights: np.ndarray | None = None, pixel_m: tuple[float, float] = (5.0, 5.0),
             water: np.ndarray | None = None, sea: np.ndarray | None = None,
             roads: list[Road] | None = None, roofs: list[Roof] | None = None) -> np.ndarray:
    """
    I materiali di una tile. `base` dai codici WorldCover (matclasses.worldcover_lookup);
    `heights` in metri (ellissoidici), `water`/`sea` maschere booleane, strade e tetti in pixel.
    """
    ids = matclasses.BY_NAME
    result = np.ascontiguousarray(base, dtype=np.uint8).copy()
    pixel_east, pixel_north = pixel_m

    # --- 2. Il terreno: il suolo nudo ripido, o in alta montagna, e' roccia.
    if heights is not None:
        bare = result == ids["BareSoil"].id
        if bare.any():
            steep = slope_degrees(heights, pixel_east, pixel_north) >= matclasses.ROCK_SLOPE_DEG
            result[bare & (steep | (heights >= matclasses.ROCK_HEIGHT_M))] = ids["Rock"].id

    # --- 3. L'acqua del database copre WorldCover (la stessa riva che si disegna).
    near_sea = None
    if water is not None:
        sea_mask = water & sea if sea is not None else np.zeros_like(water)
        result[sea_mask] = matclasses.SEA
        result[water & ~sea_mask] = matclasses.FRESH_WATER
        if sea_mask.any():
            steps = int(math.ceil(matclasses.SAND_DISTANCE_M / max(1e-3, math.sqrt(pixel_east * pixel_north))))
            near_sea = dilate(sea_mask, steps)
            # L'acqua di WorldCover attaccata al mare (la battigia, i porti) e' mare.
            result[near_sea & (result == matclasses.FRESH_WATER) & ~water] = matclasses.SEA
    # Il suolo nudo vicino al mare e in basso e' sabbia.
    if near_sea is not None:
        low = heights < matclasses.SAND_HEIGHT_M if heights is not None else np.ones_like(near_sea)
        result[near_sea & low & (result == ids["BareSoil"].id)] = ids["Sand"].id

    # --- 4. Le strade, 5. i tetti: disegnati (Pillow, in C).
    if roads or roofs:
        from PIL import Image, ImageDraw
        if roads:
            image = Image.fromarray(result)
            draw = ImageDraw.Draw(image)
            for road in roads:
                points = [(float(u), float(v)) for u, v in road.points]
                if len(points) < 2:
                    continue
                width = max(1, int(round(road.width_px)))
                draw.line(points, fill=int(road.material), width=width, joint="curve" if width > 2 else None)
            result = np.array(image, dtype=np.uint8)
        if roofs:
            layer = Image.new("L", (RASTER, RASTER), _BUILDING_NONE)
            draw = ImageDraw.Draw(layer)
            for roof in roofs:
                for index, ring in enumerate(roof.rings):
                    points = [(float(u), float(v)) for u, v in ring]
                    if len(points) < 3:
                        continue
                    draw.polygon(points, fill=int(roof.material) if index == 0 else _BUILDING_NONE)
            built = np.array(layer, dtype=np.uint8)
            covered = built != _BUILDING_NONE
            result[covered] = built[covered]
    return result


def reduce_mode(children: dict[tuple[int, int], np.ndarray]) -> np.ndarray:
    """
    Quattro figlie (chiave (0|1, 0|1): colonna, riga) -> la madre, 2 x 2 pixel -> 1:
    il materiale piu' frequente; a parita' quello che un sensore nota di piu'.
    NoData perde sempre, se c'e' altro. Le figlie che mancano sono NoData.
    """
    big = np.full((2 * RASTER, 2 * RASTER), matclasses.NO_DATA, dtype=np.uint8)
    for (column, row), child in children.items():
        big[row * RASTER:(row + 1) * RASTER, column * RASTER:(column + 1) * RASTER] = child
    stack = np.stack([big[0::2, 0::2], big[0::2, 1::2], big[1::2, 0::2], big[1::2, 1::2]])
    counts = np.zeros(stack.shape, dtype=np.int16)
    for first in range(4):
        for second in range(4):
            counts[first] += stack[first] == stack[second]
    counts[stack == matclasses.NO_DATA] = 0
    score = counts * 64 + _RANK[stack]
    best = np.argmax(score, axis=0)
    return np.take_along_axis(stack, best[np.newaxis], axis=0)[0]


_RANK = matclasses.priority_table()


# =============================================================================
#  Gli strati del database
# =============================================================================

def _levels_of(manifest: dict) -> tuple[int, int]:
    levels = [int(item["level"]) for item in manifest.get("levels", [])]
    if not levels:
        level = int(manifest.get("level", 0))
        return level, level
    return min(levels), max(levels)


class Layers:
    """
    Gli strati gia' costruiti, letti tile per tile. Ogni tile di un altro strato
    serve a piu' tile dei materiali (una tile di strade del livello 13 a quattro
    del 14, una del terreno del 12 a sedici): le letture hanno una cache.
    """

    def __init__(self, terrain: str | None = None, roads: str | None = None, buildings: str | None = None,
                 water: str | None = None):
        self.terrain = terrain
        self.roads_root = roads
        self.buildings_root = buildings
        self.water_root = water
        self.terrain_levels = _levels_of(terrain_manifest.read_manifest(terrain)) if terrain else None
        self.road_levels = _levels_of(vectorformat.read_manifest(roads)) if roads else None
        self.building_level = int(bldformat.read_manifest(buildings)["level"]) if buildings else None
        self.water_levels = _levels_of(waterformat.read_manifest(water)) if water else None
        self.geoid = None
        self.open_sea: set = set()
        if water:
            try:
                self.geoid = waterformat.read_geoid(water)
            except (OSError, ValueError):
                self.geoid = None
            try:
                self.open_sea = {tuple(int(v) for v in tile) for tile in waterformat.read_open_sea(water).tiles}
            except (OSError, ValueError):
                self.open_sea = set()

    # --- le coordinate --------------------------------------------------------------------

    @staticmethod
    def pixel_centres(level: int, x: int, y: int) -> tuple[np.ndarray, np.ndarray]:
        bounds = tiling.tile_bounds(level, x, y)
        span = tiling.tile_span_deg(level)
        steps = (np.arange(RASTER) + 0.5) / RASTER * span
        return bounds.west + steps, bounds.north - steps          # lon per colonna, lat per riga

    @staticmethod
    def to_pixels(level: int, x: int, y: int, lon: np.ndarray, lat: np.ndarray) -> np.ndarray:
        bounds = tiling.tile_bounds(level, x, y)
        span = tiling.tile_span_deg(level)
        return np.stack([(lon - bounds.west) / span * RASTER, (bounds.north - lat) / span * RASTER], axis=1)

    @staticmethod
    def ancestor(level: int, x: int, y: int, ancestor_level: int) -> tuple[int, int]:
        shift = level - ancestor_level
        return (x >> shift, y >> shift) if shift >= 0 else (x << -shift, y << -shift)

    # --- il terreno ---------------------------------------------------------------------------

    @lru_cache(maxsize=64)
    def _terrain_tile(self, level: int, x: int, y: int):
        path = os.path.join(self.terrain, tileformat.tile_relative_path(level, x, y))
        try:
            return tileformat.read_tile(path)[1]
        except (OSError, ValueError):
            return None

    def heights(self, level: int, x: int, y: int) -> np.ndarray | None:
        if not self.terrain_levels:
            return None
        source_level = max(self.terrain_levels[0], min(level, self.terrain_levels[1]))
        source_x, source_y = self.ancestor(level, x, y, source_level)
        grid = self._terrain_tile(source_level, source_x, source_y)
        if grid is None:
            return None
        lon, lat = self.pixel_centres(level, x, y)
        bounds = tiling.tile_bounds(source_level, source_x, source_y)
        span = tiling.tile_span_deg(source_level)
        posts = grid.shape[0] - 1
        fx = np.clip((lon - bounds.west) / span * posts, 0, posts)
        fy = np.clip((bounds.north - lat) / span * posts, 0, posts)
        x0 = np.minimum(np.floor(fx).astype(int), posts - 1)
        y0 = np.minimum(np.floor(fy).astype(int), posts - 1)
        tx, ty = fx - x0, fy - y0
        g = grid.astype(np.float64)
        top = g[y0][:, x0] * (1 - tx) + g[y0][:, x0 + 1] * tx
        bottom = g[y0 + 1][:, x0] * (1 - tx) + g[y0 + 1][:, x0 + 1] * tx
        return (top * (1 - ty)[:, None] + bottom * ty[:, None]).astype(np.float32)

    # --- l'acqua -------------------------------------------------------------------------------

    @lru_cache(maxsize=64)
    def _water_tile(self, level: int, x: int, y: int):
        path = os.path.join(self.water_root, waterformat.tile_relative_path(level, x, y))
        try:
            return waterformat.read_tile(path)
        except (OSError, ValueError):
            return None

    def in_open_sea(self, level: int, x: int, y: int) -> bool:
        for sea_level, sea_x, sea_y in self.open_sea:
            if sea_level <= level and self.ancestor(level, x, y, sea_level) == (sea_x, sea_y):
                return True
        return False

    def geoid_at(self, lon: np.ndarray, lat: np.ndarray) -> np.ndarray:
        if self.geoid is None:
            return np.full(np.broadcast(lon, lat).shape, 45.0)       # il geoide medio in Italia
        grid, (origin_lon, origin_lat, spacing) = self.geoid
        column = np.clip(np.round((lon - origin_lon) / spacing).astype(int), 0, grid.shape[1] - 1)
        row = np.clip(np.round((origin_lat - lat) / spacing).astype(int), 0, grid.shape[0] - 1)
        return grid[row, column].astype(np.float64)

    def water(self, level: int, x: int, y: int) -> tuple[np.ndarray, np.ndarray] | None:
        """(acqua, mare): maschere della tile; None se lo strato non sa niente di qui."""
        if not self.water_levels:
            return None
        if self.in_open_sea(level, x, y):
            full = np.ones((RASTER, RASTER), dtype=bool)
            return full, full
        source_level = max(self.water_levels[0], min(level, self.water_levels[1]))
        source_x, source_y = self.ancestor(level, x, y, source_level)
        tile = self._water_tile(source_level, source_x, source_y)
        if tile is None:
            return None
        lon, lat = self.pixel_centres(level, x, y)
        bounds = tiling.tile_bounds(source_level, source_x, source_y)
        span = tiling.tile_span_deg(source_level)
        column = np.clip(((lon - bounds.west) / span * waterformat.RASTER).astype(int), 0, waterformat.RASTER - 1)
        row = np.clip(((bounds.north - lat) / span * waterformat.RASTER).astype(int), 0, waterformat.RASTER - 1)
        water = tile.sdf[row][:, column] > waterformat.SDF_ZERO
        has_sea = bool(tile.flags & waterclasses.TILE_SEA)
        has_inland = bool(tile.flags & (waterclasses.TILE_LAKE | waterclasses.TILE_RIVER))
        if has_sea and not has_inland:
            sea = water.copy()
        elif not has_sea:
            sea = np.zeros_like(water)
        else:
            # Tutti e due: e' mare l'acqua che sta al livello del mare (la superficie sul geoide).
            posts = waterformat.POSTS - 1
            post_column = np.clip(np.round((lon - bounds.west) / span * posts).astype(int), 0, posts)
            post_row = np.clip(np.round((bounds.north - lat) / span * posts).astype(int), 0, posts)
            surface = tile.surface[post_row][:, post_column].astype(np.float64)
            undulation = self.geoid_at(lon[np.newaxis, :], lat[:, np.newaxis])
            with np.errstate(invalid="ignore"):
                sea = water & np.isfinite(surface) & (surface - undulation < 2.0)
        return water, sea

    # --- le strade --------------------------------------------------------------------------

    @lru_cache(maxsize=64)
    def _road_tile(self, level: int, x: int, y: int):
        path = os.path.join(self.roads_root, vectorformat.tile_relative_path(level, x, y))
        try:
            return vectorformat.read_tile(path)
        except (OSError, ValueError):
            return None

    def roads(self, level: int, x: int, y: int, pixel_m: float) -> list[Road]:
        if not self.road_levels:
            return []
        source_level = max(self.road_levels[0], min(level, self.road_levels[1]))
        source_x, source_y = self.ancestor(level, x, y, source_level)
        tile = self._road_tile(source_level, source_x, source_y)
        if tile is None:
            return []
        ranked = []
        for feature in tile.features:
            material = matclasses.road_material(feature.class_id, feature.flags)
            if material is None or len(feature.points) < 2:
                continue
            lon, lat = vectorformat.local_to_lonlat(source_level, source_x, source_y,
                                                    feature.points[:, 0], feature.points[:, 1])
            points = self.to_pixels(level, x, y, lon, lat)
            road_class = roadclasses.BY_ID[feature.class_id]
            ranked.append(((feature.layer, road_class.rank),
                           Road(material, feature.width_dm / 10.0 / pixel_m, points)))
        ranked.sort(key=lambda item: item[0])
        return [road for _, road in ranked]

    # --- gli edifici -------------------------------------------------------------------------

    @lru_cache(maxsize=256)
    def _building_tile(self, level: int, x: int, y: int):
        path = bldformat.tile_path(self.buildings_root, level, x, y)
        try:
            return bldformat.read_tile(path)
        except (OSError, ValueError):
            return None

    def roofs(self, level: int, x: int, y: int) -> list[Roof]:
        if self.building_level is None:
            return []
        source = self.building_level
        bounds = tiling.tile_bounds(level, x, y)
        span = tiling.tile_span_deg(source)
        # Le tile degli edifici che toccano questa, piu' un giro: un edificio sta nella tile del suo centro.
        x0, y0, x1, y1 = tiling.tile_range_for_bbox(source, bounds.west - span, bounds.south - span,
                                                    bounds.east + span, bounds.north + span)
        roofs = []
        for tile_y in range(y0, y1 + 1):
            for tile_x in range(x0, x1 + 1):
                tile = self._building_tile(source, tile_x, tile_y)
                if tile is None:
                    continue
                for building in tile.buildings:
                    if building.flags & bldclasses.FLAG_OUTLINE or not building.rings:
                        continue
                    rings = []
                    for ring in building.rings:
                        lon, lat = bldformat.dequantize(source, tile_x, tile_y, ring)
                        rings.append(self.to_pixels(level, x, y, lon, lat))
                    outer = rings[0]
                    if (outer[:, 0].max() < 0 or outer[:, 0].min() > RASTER
                            or outer[:, 1].max() < 0 or outer[:, 1].min() > RASTER):
                        continue
                    roofs.append(Roof(matclasses.roof_material(building.building_class, building.roof), rings))
        return roofs


# =============================================================================
#  WorldCover
# =============================================================================

class WorldCoverReader:
    """Legge i codici WorldCover di un riquadro (GDAL). Si puo' passare a un altro processo."""

    def __init__(self, sources: list[str]):
        self.sources = list(sources)
        self._vrt = None

    def __getstate__(self):
        return {"sources": self.sources, "_vrt": None}

    def __call__(self, west: float, south: float, east: float, north: float, side: int) -> np.ndarray:
        from osgeo import gdal
        from . import vegbuild
        gdal.UseExceptions()
        if self._vrt is None:
            vegbuild.configure_gdal_for_http()
            self._vrt = gdal.BuildVRT(f"/vsimem/geoworld_materials_{os.getpid()}.vrt", self.sources)
        warped = gdal.Warp("", self._vrt, format="MEM", outputBounds=(west, south, east, north),
                           width=side, height=side, dstSRS="EPSG:4326", resampleAlg="near",
                           outputType=gdal.GDT_Byte, multithread=True)
        return warped.GetRasterBand(1).ReadAsArray()


# =============================================================================
#  Un blocco
# =============================================================================

_WORKER: dict = {}


def _init_worker(layers_args: dict, cover_reader) -> None:
    _WORKER["layers"] = Layers(**layers_args)
    _WORKER["cover"] = cover_reader


def classify_tile(layers: Layers, level: int, x: int, y: int, base: np.ndarray) -> np.ndarray:
    pixel_east, pixel_north = pixel_size_metres(level, y)
    pixel = math.sqrt(pixel_east * pixel_north)
    heights = layers.heights(level, x, y)
    water = layers.water(level, x, y)
    return classify(base, heights=heights, pixel_m=(pixel_east, pixel_north),
                    water=water[0] if water else None, sea=water[1] if water else None,
                    roads=layers.roads(level, x, y, pixel), roofs=layers.roofs(level, x, y))


def build_block(*, output: str, level: int, block_level: int, block_x: int, block_y: int,
                tile_range: tuple[int, int, int, int], layers: Layers, cover_reader) -> dict:
    """Un blocco: classifica, fa la piramide fino al livello del blocco, scrive. Ritorna i conteggi."""
    shift = level - block_level
    side = RASTER << shift
    bounds = tiling.tile_bounds(block_level, block_x, block_y)
    codes = np.asarray(cover_reader(bounds.west, bounds.south, bounds.east, bounds.north, side), dtype=np.uint8)
    if codes.shape != (side, side):
        raise ValueError(f"WorldCover: {codes.shape}, attesi ({side}, {side})")
    base = matclasses.worldcover_lookup()[codes]

    x0, y0, x1, y1 = tile_range
    pyramid: dict[int, dict[tuple[int, int], np.ndarray]] = {level: {}}
    counts = np.zeros(256, dtype=np.int64)
    for row in range(1 << shift):
        for column in range(1 << shift):
            tile_x, tile_y = (block_x << shift) + column, (block_y << shift) + row
            if not (x0 <= tile_x <= x1 and y0 <= tile_y <= y1):
                continue
            tile_base = base[row * RASTER:(row + 1) * RASTER, column * RASTER:(column + 1) * RASTER]
            materials = classify_tile(layers, level, tile_x, tile_y, tile_base)
            if not np.any(materials != matclasses.NO_DATA):
                continue
            pyramid[level][(tile_x, tile_y)] = materials
            counts += np.bincount(materials.ravel(), minlength=256)

    for current in range(level - 1, block_level - 1, -1):
        parents: dict[tuple[int, int], dict] = {}
        for (tile_x, tile_y), materials in pyramid[current + 1].items():
            parents.setdefault((tile_x >> 1, tile_y >> 1), {})[(tile_x & 1, tile_y & 1)] = materials
        pyramid[current] = {key: reduce_mode(children) for key, children in parents.items()}

    # Una tile uniforme sotto il livello del blocco non si scrive: nella madre il
    # suo quarto ha lo stesso materiale (il piu' frequente di quattro pixel
    # uguali e' quello), e il runtime prende la tile piu' fine che c'e'. Quelle
    # del livello del blocco si scrivono sempre: i livelli sopra si fanno da loro.
    written = {current: 0 for current in pyramid}
    for current in range(block_level, level + 1):
        for (tile_x, tile_y), materials in pyramid[current].items():
            path = matformat.tile_path(output, current, tile_x, tile_y)
            tile = matformat.MaterialTile(current, tile_x, tile_y, materials)
            if current > block_level and tile.uniform is not None:
                if os.path.exists(path):
                    os.remove(path)         # un rifacimento non deve mescolare con un giro vecchio
                continue
            matformat.write_tile_atomic(path, matformat.encode_tile(tile))
            written[current] += 1
    return {"counts": counts[:matclasses.COUNT].tolist(), "written": {str(k): v for k, v in written.items()}}


def _block_job(job: dict) -> tuple[str, dict]:
    result = build_block(layers=_WORKER["layers"], cover_reader=_WORKER["cover"], **job)
    return f"{job['block_x']}_{job['block_y']}", result


# =============================================================================
#  Il comando
# =============================================================================

def _read_done(path: str) -> dict:
    try:
        with open(path, "r", encoding="utf-8") as handle:
            return json.load(handle)
    except (FileNotFoundError, ValueError):
        return {}


def _write_done(path: str, done: dict) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    temporary = f"{path}.tmp"
    with open(temporary, "w", encoding="utf-8") as handle:
        json.dump(done, handle)
    os.replace(temporary, path)


def _upper_levels(output: str, block_level: int, min_level: int, report: Callable[[str], None]) -> None:
    """I livelli sopra il blocco, dalle tile scritte del livello sotto (sempre tutte: sono poche)."""
    for current in range(block_level - 1, min_level - 1, -1):
        parents: dict[tuple[int, int], dict] = {}
        child_root = os.path.join(output, str(current + 1))
        for directory, _, files in os.walk(child_root):
            for file_name in files:
                if not file_name.endswith(matformat.TILE_EXTENSION):
                    continue
                tile = matformat.read_tile(os.path.join(directory, file_name))
                parents.setdefault((tile.x >> 1, tile.y >> 1), {})[(tile.x & 1, tile.y & 1)] = tile.materials
        level_root = os.path.join(output, str(current))
        for directory, _, files in os.walk(level_root):          # niente avanzi di un giro precedente
            for file_name in files:
                if file_name.endswith(matformat.TILE_EXTENSION):
                    os.remove(os.path.join(directory, file_name))
        for (tile_x, tile_y), children in parents.items():
            tile = matformat.MaterialTile(current, tile_x, tile_y, reduce_mode(children))
            matformat.write_tile_atomic(matformat.tile_path(output, current, tile_x, tile_y), matformat.encode_tile(tile))
        report(f"      livello {current}: {len(parents)} tile")


def _write_indices(output: str, min_level: int, level: int) -> list[dict]:
    levels = []
    for current in range(min_level, level + 1):
        entries = []
        for directory, _, files in os.walk(os.path.join(output, str(current))):
            for file_name in files:
                if not file_name.endswith(matformat.TILE_EXTENSION):
                    continue
                path = os.path.join(directory, file_name)
                with open(path, "rb") as handle:
                    blob = handle.read()
                flags, _, tile_x, tile_y, uniform, _ = matformat.decode_header(blob)
                entries.append(matformat.MaterialTileEntry(tile_x, tile_y, flags, uniform, len(blob)))
        matformat.write_index(output, current, entries)
        levels.append({"level": current, "tile_count": len(entries)})
    return levels


def build(*, output: str, terrain_root: str, bbox: tuple | None = None, worldcover: str | None = None,
          roads_root: str | None = None, buildings_root: str | None = None, water_root: str | None = None,
          name: str = "materiali", level: int = DEFAULT_LEVEL, min_level: int = DEFAULT_MIN_LEVEL,
          jobs: int = 1, force: bool = False, cover_reader=None,
          report: Callable[[str], None] = print) -> dict:
    if min_level > level:
        raise ValueError(f"il livello minimo ({min_level}) sta sotto il massimo ({level})?")
    block_level = max(min_level, level - BLOCK_LEVELS)

    # --- 1. L'area e gli strati -----------------------------------------------------------------
    if bbox is None:
        box = terrain_manifest.read_manifest(terrain_root)["boundingBox"]
        bbox = (box["west"], box["south"], box["east"], box["north"])
    west, south, east, north = bbox
    layers_args = {"terrain": terrain_root, "roads": roads_root, "buildings": buildings_root, "water": water_root}
    layers = Layers(**layers_args)
    present = [label for label, root in (("terreno", terrain_root), ("acqua", water_root), ("strade", roads_root),
                                         ("edifici", buildings_root)) if root]
    report(f"[1/4] area: ovest {west:.4f}, sud {south:.4f}, est {east:.4f}, nord {north:.4f}; "
           f"strati: {', '.join(present)}")
    tile_range = tiling.tile_range_for_bbox(level, west, south, east, north)
    x0, y0, x1, y1 = tile_range

    # --- 2. WorldCover ------------------------------------------------------------------------------
    sources_note = {"worldcover": "lettore fornito (test)"}
    if cover_reader is None:
        from . import vegbuild
        first, last = tiling.tile_bounds(level, x0, y0), tiling.tile_bounds(level, x1, y1)
        extent = (first.west, last.south, last.east, first.north)
        report("[2/4] ESA WorldCover 10 m" + (f" da {worldcover}" if worldcover else " dal bucket pubblico (lettura a pezzi)"))
        sources = vegbuild.worldcover_sources(extent, worldcover, report)
        cover_reader = WorldCoverReader(sources)
        sources_note = {"worldcover": {"name": "ESA WorldCover 10m 2021 v200", "license": "CC BY 4.0",
                                       "files": [os.path.basename(path) for path in sources]}}
    else:
        report("[2/4] WorldCover: lettore fornito")

    # --- 3. I blocchi --------------------------------------------------------------------------------
    shift = level - block_level
    blocks = sorted({(tile_x >> shift, tile_y >> shift) for tile_y in range(y0, y1 + 1) for tile_x in range(x0, x1 + 1)})
    done_path = os.path.join(output, "_work", f"blocks_{level}.json")
    done = {} if force else _read_done(done_path)
    if done.get("_rules") != matclasses.RULES_VERSION or done.get("_layers") != present:
        done = {}                                   # regole o strati diversi: si rifa' tutto
    done["_rules"], done["_layers"] = matclasses.RULES_VERSION, present
    todo = [block for block in blocks if f"{block[0]}_{block[1]}" not in done]
    report(f"[3/4] {len(blocks)} blocchi da ~{tiling.tile_span_deg(block_level) * 111:.0f} km "
           f"({len(blocks) - len(todo)} gia' fatti), {(x1 - x0 + 1) * (y1 - y0 + 1)} tile del livello {level}")
    started = time.time()
    jobs_list = [{"output": output, "level": level, "block_level": block_level, "block_x": block_x,
                  "block_y": block_y, "tile_range": tile_range} for block_x, block_y in todo]

    def record(key: str, result: dict, number: int) -> None:
        done[key] = result
        _write_done(done_path, done)
        report(f"      blocco {number}/{len(todo)}: {sum(result['written'].values())} tile ({time.time() - started:.0f}s)")

    if jobs <= 1 or len(jobs_list) <= 1:
        for number, job in enumerate(jobs_list, start=1):
            result = build_block(layers=layers, cover_reader=cover_reader, **job)
            record(f"{job['block_x']}_{job['block_y']}", result, number)
    else:
        with ProcessPoolExecutor(max_workers=jobs, initializer=_init_worker,
                                 initargs=(layers_args, cover_reader)) as pool:
            futures = [pool.submit(_block_job, job) for job in jobs_list]
            for number, future in enumerate(as_completed(futures), start=1):
                key, result = future.result()
                record(key, result, number)

    # --- 4. I livelli sopra, gli indici, il manifest ----------------------------------------------
    report("[4/4] livelli grossolani, indici e manifest")
    _upper_levels(output, block_level, min_level, report)
    levels = _write_indices(output, min_level, level)
    counts = np.zeros(matclasses.COUNT, dtype=np.int64)
    for key, result in done.items():
        if not key.startswith("_"):
            counts += np.asarray(result["counts"], dtype=np.int64)
    total = int(counts[1:].sum())
    cover = {material.name: round(float(counts[material.id]) / total, 4)
             for material in matclasses.MATERIALS if material.id and counts[material.id] > 0} if total else {}
    sources = dict(sources_note)
    sources["layers"] = {label: os.path.abspath(root) for label, root in
                         (("terrain", terrain_root), ("water", water_root), ("roads", roads_root),
                          ("buildings", buildings_root)) if root}
    matformat.write_manifest(output, matformat.build_manifest(
        dataset_name=name, bbox=bbox, levels=levels, cover=cover, sources=sources,
        pipeline_version=PIPELINE_VERSION))
    tiles = sum(item["tile_count"] for item in levels)
    report(f"      {tiles} tile in {len(levels)} livelli; " + ", ".join(
        f"{name_} {100.0 * share:.1f}%" for name_, share in sorted(cover.items(), key=lambda item: -item[1])[:6]))
    return {"tiles": tiles, "levels": levels, "cover": cover}


def verify(root: str, report: Callable[[str], None] = print) -> int:
    """Controlla un dataset: manifest, indici, ogni tile (chiave, flag, dimensione). Ritorna i problemi."""
    manifest = matformat.read_manifest(root)
    problems = 0
    total = 0
    for item in manifest["levels"]:
        current = int(item["level"])
        entries = matformat.read_index(root, current)
        if len(entries) != int(item["tile_count"]):
            report(f"  livello {current}: l'indice ha {len(entries)} tile, il manifest {item['tile_count']}")
            problems += 1
        for entry in entries:
            path = matformat.tile_path(root, current, entry.x, entry.y)
            try:
                tile = matformat.read_tile(path)
            except (OSError, ValueError) as error:
                report(f"  {path}: {error}")
                problems += 1
                continue
            if (tile.level, tile.x, tile.y) != (current, entry.x, entry.y):
                report(f"  {path}: la tile dichiara {tile.level}/{tile.x}/{tile.y}")
                problems += 1
            if os.path.getsize(path) != entry.size or matformat.tile_flags(tile.materials) != entry.flags:
                report(f"  {path}: dimensione o flag diversi dall'indice")
                problems += 1
        total += len(entries)
    # Ogni punto coperto al livello piu' fine ha un antenato al livello piu' grossolano.
    finest, coarsest = int(manifest["maxLevel"]), int(manifest["minLevel"])
    if finest > coarsest:
        coarse = {(entry.x, entry.y) for entry in matformat.read_index(root, coarsest)}
        orphans = sum(1 for entry in matformat.read_index(root, finest)
                      if (entry.x >> (finest - coarsest), entry.y >> (finest - coarsest)) not in coarse)
        if orphans:
            report(f"  {orphans} tile del livello {finest} senza antenato al livello {coarsest}")
            problems += 1
    report(f"{total} tile in {len(manifest['levels'])} livelli: {problems} problemi")
    return problems


def material_at(root: str, lon: float, lat: float) -> tuple[int, int]:
    """(materiale, livello) nel punto: la tile piu' fine che c'e' (come fara' il runtime)."""
    manifest = matformat.read_manifest(root)
    for current in range(int(manifest["maxLevel"]), int(manifest["minLevel"]) - 1, -1):
        tile_x, tile_y = tiling.tile_for_lonlat(current, lon, lat)
        path = matformat.tile_path(root, current, tile_x, tile_y)
        if not os.path.exists(path):
            continue
        tile = matformat.read_tile(path)
        bounds = tiling.tile_bounds(current, tile_x, tile_y)
        span = tiling.tile_span_deg(current)
        column = min(RASTER - 1, int((lon - bounds.west) / span * RASTER))
        row = min(RASTER - 1, int((bounds.north - lat) / span * RASTER))
        return int(tile.materials[row, column]), current
    return matclasses.NO_DATA, -1
