"""
Test dello strato dei materiali (i sensori): la tabella e il contratto con il
C++, il formato .gmt, le regole della classificazione, la riduzione della
piramide e un database finto intero (terreno, acqua, strade, edifici scritti
qui con i formati veri) costruito con un WorldCover finto. Niente GDAL e
niente rete: la classificazione e' pura.
"""
import json
import os
import re
import shutil
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from geoworld import (bldclasses, bldformat, matbuild, matclasses, matformat, roadclasses,  # noqa: E402
                      tileformat, tiling, vectorformat, waterclasses, waterformat)

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
TILES_PUBLIC = os.path.join(REPO, "Plugins", "GeoWorld", "Source", "GeoTiles", "Public", "Tiles")
CLASSES_HEADER = os.path.join(TILES_PUBLIC, "MaterialClasses.h")
FORMAT_HEADER = os.path.join(TILES_PUBLIC, "MaterialTileFormat.h")
FIXTURE = os.path.join(REPO, "Plugins", "GeoWorld", "Source", "GeoTiles", "TestData", "materials_fixture.gmt")

M = {material.name: material.id for material in matclasses.MATERIALS}


def _read(path):
    with open(path, encoding="utf-8") as handle:
        return handle.read()


class ContractWithCpp(unittest.TestCase):
    """I numeri stanno nei file su disco e le proprieta' nei sensori: Python e C++ dicono le stesse cose."""

    def test_enum(self):
        body = re.search(r"enum class EMaterialClass[^{]*\{(.*?)\};", _read(CLASSES_HEADER), re.S)
        self.assertIsNotNone(body)
        cpp = {name: int(value) for name, value in re.findall(r"^\s*(\w+)\s*=\s*(\d+),", body.group(1), re.M)}
        self.assertEqual(cpp, M, "MaterialClasses.h e matclasses.py non coincidono")
        count = re.search(r"MaterialClassCount\s*=\s*(\d+);", _read(CLASSES_HEADER))
        self.assertEqual(int(count.group(1)), matclasses.COUNT)

    def test_property_table(self):
        rows = re.findall(r'^\s*\{\s*"(\w+)",\s*([-0-9., ]+?)\s*\},', _read(CLASSES_HEADER), re.M)
        self.assertEqual([name for name, _ in rows], [material.name for material in matclasses.MATERIALS],
                         "le righe della tabella C++ sono nell'ordine dell'enum")
        for (name, numbers), material in zip(rows, matclasses.MATERIALS):
            values = [float(value) for value in numbers.split(",")]
            expected = [material.emissivity, material.albedo, material.nir, material.conductivity, material.density,
                        material.heat_capacity, material.layer_m, material.evaporation, material.radar_db]
            self.assertEqual(len(values), 9, name)
            for got, want in zip(values, expected):
                self.assertAlmostEqual(got, want, places=9, msg=f"{name}: {values} contro {expected}")

    def test_format_constants(self):
        header = _read(FORMAT_HEADER)

        def constant(name):
            match = re.search(rf"{name}\s*=\s*([0-9a-fA-Fx<> ]+?)u?;", header)
            self.assertIsNotNone(match, name)
            return eval(match.group(1))                  # noqa: S307 -- costanti dell'header

        self.assertEqual(constant("MaterialTileMagic").to_bytes(4, "little"), matformat.MAGIC)
        self.assertEqual(constant("MaterialIndexMagic").to_bytes(4, "little"), matformat.INDEX_MAGIC)
        self.assertEqual(constant("MaterialTileVersion"), matformat.FORMAT_VERSION)
        self.assertEqual(constant("MaterialTileHeaderBytes"), matformat.HEADER.size)
        self.assertEqual(constant("MaterialRaster"), matformat.RASTER)
        self.assertEqual(constant("MaterialTileUniform"), matformat.TILE_UNIFORM)
        self.assertEqual(constant("MaterialTileWater"), matformat.TILE_WATER)
        self.assertEqual(constant("MaterialTileRoads"), matformat.TILE_ROADS)
        self.assertEqual(constant("MaterialTileRoofs"), matformat.TILE_ROOFS)
        self.assertEqual(matformat.INDEX_RECORD.size, 16)
        self.assertEqual(matformat.INDEX_HEADER.size, 16)

    def test_fixture_is_up_to_date(self):
        with open(FIXTURE, "rb") as handle:
            self.assertEqual(handle.read(), matformat.fixture_bytes(),
                             "rigenera la fixture: python -c \"from geoworld import matformat; ...\"")

    def test_fixture_key_is_turin(self):
        tile = matformat.fixture_tile()
        self.assertEqual(tiling.tile_for_lonlat(tile.level, 7.68, 45.07), (tile.x, tile.y))


class Tables(unittest.TestCase):
    def test_tables_are_consistent(self):
        matclasses.check_tables()

    def test_physics_order(self):
        by = matclasses.BY_NAME
        self.assertLess(by["RoofMetal"].emissivity, 0.5)
        self.assertGreater(by["Forest"].nir, 3 * by["Asphalt"].nir)
        self.assertGreater(by["Sea"].thermal_inertia, by["Rock"].thermal_inertia)
        self.assertGreater(by["Rock"].thermal_inertia, by["Asphalt"].thermal_inertia)
        self.assertGreater(by["Asphalt"].thermal_inertia, by["Sand"].thermal_inertia)
        self.assertGreater(by["Urban"].radar_db, by["Grass"].radar_db)

    def test_worldcover_lookup(self):
        lookup = matclasses.worldcover_lookup()
        self.assertEqual(lookup[10], M["Forest"])
        self.assertEqual(lookup[50], M["Urban"])
        self.assertEqual(lookup[80], M["FreshWater"])
        self.assertEqual(lookup[95], M["Wetland"])
        self.assertEqual(lookup[0], M["NoData"])
        self.assertEqual(lookup[123], M["NoData"])

    def test_roads(self):
        motorway, track, path = (roadclasses.BY_NAME[name].id for name in ("motorway", "track", "path"))
        rail, runway = roadclasses.BY_NAME["rail"].id, roadclasses.BY_NAME["runway"].id
        self.assertEqual(matclasses.road_material(motorway, 0), M["Asphalt"])
        self.assertEqual(matclasses.road_material(motorway, roadclasses.FLAG_UNPAVED), M["Unpaved"])
        self.assertIsNone(matclasses.road_material(motorway, roadclasses.FLAG_TUNNEL), "le gallerie non si vedono")
        self.assertIsNone(matclasses.road_material(path, 0), "i sentieri non si disegnano")
        self.assertEqual(matclasses.road_material(track, 0), M["Unpaved"])
        self.assertEqual(matclasses.road_material(rail, 0), M["Ballast"])
        self.assertEqual(matclasses.road_material(runway, 0), M["Asphalt"])
        self.assertEqual(matclasses.road_material(runway, roadclasses.FLAG_UNPAVED), M["Grass"],
                         "una pista sterrata e' un prato")
        self.assertIsNone(matclasses.road_material(250, 0))

    def test_roofs(self):
        classes = bldclasses.BY_NAME
        flat, gabled = bldclasses.ROOF_SHAPES["Flat"], bldclasses.ROOF_SHAPES["Gabled"]
        self.assertEqual(matclasses.roof_material(classes["House"].id, 0), M["RoofTiles"])
        self.assertEqual(matclasses.roof_material(classes["House"].id, flat), M["RoofFlat"])
        self.assertEqual(matclasses.roof_material(classes["Commercial"].id, gabled), M["RoofFlat"])
        self.assertEqual(matclasses.roof_material(classes["Industrial"].id, flat), M["RoofMetal"],
                         "un capannone col tetto piano resta di lamiera")
        self.assertEqual(matclasses.roof_material(classes["Agricultural"].id, 0), M["RoofMetal"])


class Format(unittest.TestCase):
    def tile(self, materials, key=(14, 100, 200)):
        return matformat.MaterialTile(*key, np.asarray(materials, dtype=np.uint8))

    def test_roundtrip(self):
        materials = np.full((256, 256), M["Grass"], dtype=np.uint8)
        materials[10:20, :] = M["Asphalt"]
        materials[100, 100] = M["Sea"]
        blob = matformat.encode_tile(self.tile(materials))
        back = matformat.decode_tile(blob)
        self.assertTrue(np.array_equal(back.materials, materials))
        flags = matformat.decode_header(blob)[0]
        self.assertEqual(flags, matformat.TILE_ROADS | matformat.TILE_WATER)
        self.assertIsNone(back.uniform)

    def test_uniform(self):
        blob = matformat.encode_tile(self.tile(np.full((256, 256), M["Sea"])))
        flags, _, _, _, uniform, _ = matformat.decode_header(blob)
        self.assertEqual(flags, matformat.TILE_UNIFORM | matformat.TILE_WATER)
        self.assertEqual(uniform, M["Sea"])
        self.assertLess(len(blob), 200, "una tile uniforme pesa poco")

    def test_rejects_damage(self):
        blob = matformat.encode_tile(self.tile(np.full((256, 256), M["Forest"])))
        with self.assertRaises(ValueError):
            matformat.decode_tile(blob[:-1])
        with self.assertRaises(ValueError):
            matformat.decode_tile(b"XXXX" + blob[4:])
        with self.assertRaises(ValueError):
            matformat.encode_tile(self.tile(np.full((256, 256), 99)))
        with self.assertRaises(ValueError):
            matformat.encode_tile(matformat.MaterialTile(14, 0, 0, np.zeros((128, 128), dtype=np.uint8)))

    def test_index_roundtrip(self):
        folder = tempfile.mkdtemp()
        try:
            entries = [matformat.MaterialTileEntry(5, 7, matformat.TILE_UNIFORM, M["Sea"], 120),
                       matformat.MaterialTileEntry(4, 7, 0, 0, 9000)]
            matformat.write_index(folder, 12, entries)
            back = matformat.read_index(folder, 12)
            self.assertEqual([(entry.x, entry.y, entry.uniform) for entry in back], [(4, 7, 0), (5, 7, M["Sea"])])
            path = os.path.join(folder, "12", "index.bin")
            with open(path, "r+b") as handle:
                handle.truncate(os.path.getsize(path) - 1)
            with self.assertRaises(ValueError):
                matformat.read_index(folder, 12)
        finally:
            shutil.rmtree(folder)


class Classify(unittest.TestCase):
    def test_rock(self):
        base = np.full((256, 256), M["BareSoil"], dtype=np.uint8)
        heights = np.zeros((256, 256), dtype=np.float32)
        heights[:, 128:] = np.arange(128) * 5.0         # 45 gradi con pixel da 5 m
        heights[:20, :20] = 2500.0                      # alta montagna, piatta
        result = matbuild.classify(base, heights=heights, pixel_m=(5.0, 5.0))
        self.assertEqual(result[128, 200], M["Rock"], "il ripido e' roccia")
        self.assertEqual(result[128, 60], M["BareSoil"], "il piano resta suolo nudo")
        self.assertEqual(result[5, 5], M["Rock"], "sopra i 2200 m: roccia")
        grass = np.full((256, 256), M["Grass"], dtype=np.uint8)
        self.assertTrue(np.all(matbuild.classify(grass, heights=heights, pixel_m=(5.0, 5.0)) == M["Grass"]),
                        "un prato ripido resta prato")

    def test_water_and_sand(self):
        base = np.full((256, 256), M["BareSoil"], dtype=np.uint8)
        base[:, 200:] = M["Crops"]
        base[0:3, 40:60] = M["FreshWater"]                 # acqua di WorldCover attaccata al mare
        heights = np.full((256, 256), 20.0, dtype=np.float32)
        heights[128:, :] = 300.0                          # a sud la collina
        water = np.zeros((256, 256), dtype=bool)
        water[:, :32] = True                              # il mare a ovest
        lake = np.zeros((256, 256), dtype=bool)
        lake[200:220, 150:170] = True
        sea = water.copy()
        water |= lake
        result = matbuild.classify(base, heights=heights, pixel_m=(5.0, 5.0), water=water, sea=sea)
        self.assertEqual(result[50, 10], M["Sea"])
        self.assertEqual(result[210, 160], M["FreshWater"], "il lago e' acqua dolce")
        self.assertEqual(result[50, 40], M["Sand"], "suolo nudo basso a 40 m dal mare: sabbia")
        self.assertEqual(result[50, 100], M["BareSoil"], "a 340 m dal mare: no")
        self.assertEqual(result[200, 40], M["BareSoil"], "vicino al mare ma a 300 m di quota: no")
        self.assertEqual(result[50, 210], M["Crops"], "i campi restano campi")
        self.assertEqual(result[1, 50], M["Sea"], "l'acqua di WorldCover attaccata al mare e' mare")

    def test_roads_and_roofs(self):
        base = np.full((256, 256), M["Crops"], dtype=np.uint8)
        roads = [matbuild.Road(M["Asphalt"], 4.0, np.array([[0.0, 100.0], [256.0, 100.0]])),
                 matbuild.Road(M["Ballast"], 1.0, np.array([[50.0, 0.0], [50.0, 256.0]]))]
        outer = np.array([[120.0, 150.0], [200.0, 150.0], [200.0, 230.0], [120.0, 230.0]])
        court = np.array([[150.0, 180.0], [170.0, 180.0], [170.0, 200.0], [150.0, 200.0]])
        roofs = [matbuild.Roof(M["RoofTiles"], [outer, court])]
        water = np.zeros((256, 256), dtype=bool)
        water[95:105, 0:30] = True                        # un ponte: la strada passa sopra
        result = matbuild.classify(base, water=water, sea=np.zeros_like(water), roads=roads, roofs=roofs)
        self.assertEqual(result[100, 128], M["Asphalt"])
        self.assertEqual(result[100, 10], M["Asphalt"], "sul ponte la strada copre l'acqua")
        self.assertEqual(result[97, 10], M["FreshWater"])
        self.assertEqual(result[150, 50], M["Ballast"])
        self.assertEqual(result[160, 130], M["RoofTiles"])
        self.assertEqual(result[190, 160], M["Crops"], "nel cortile resta quello che c'era")
        width = int(np.sum(result[:, 128] == M["Asphalt"]))
        self.assertIn(width, (4, 5), "la strada e' larga quanto dice")

    def test_reduce_mode(self):
        a = np.full((256, 256), M["Forest"], dtype=np.uint8)
        b = a.copy()
        b[:, :] = M["Grass"]
        b[0:2, 0:2] = M["Asphalt"]                        # un blocco 2x2 intero: vince
        b[2, 2] = M["Asphalt"]                            # un pixel solo su quattro: perde
        parent = matbuild.reduce_mode({(0, 0): b, (1, 0): a})
        self.assertEqual(parent.shape, (256, 256))
        self.assertEqual(parent[0, 0], M["Asphalt"])
        self.assertEqual(parent[1, 1], M["Grass"])
        self.assertEqual(parent[0, 200], M["Forest"])
        self.assertEqual(parent[200, 0], M["NoData"], "le figlie che mancano sono NoData")
        tie = np.full((256, 256), M["Grass"], dtype=np.uint8)
        tie[0, 0] = tie[1, 1] = M["Sea"]                   # 2 contro 2: vince il mare (PRIORITY)
        self.assertEqual(matbuild.reduce_mode({(0, 0): tie})[0, 0], M["Sea"])
        lonely = np.full((256, 256), M["NoData"], dtype=np.uint8)
        lonely[0, 0] = M["Rock"]                           # uno contro tre NoData: vince la roccia
        self.assertEqual(matbuild.reduce_mode({(0, 0): lonely})[0, 0], M["Rock"])


# =============================================================================
#  Un database finto intero
# =============================================================================

LEVEL = 13
MIN_LEVEL = 9
BBOX = (14.20, 40.78, 14.30, 40.86)
COAST_LAT = 40.815        # il mare a sud
LAKE = (14.205, 40.845, 14.215, 40.852)
ROAD_LAT = 40.83
HILL_LON = 14.29          # a est: suolo nudo ripido
BARE_BAND = (40.815, 40.818)


def synthetic_cover(west, south, east, north, side):
    """WorldCover finto: bosco a ovest di 14,23, campi a est, suolo nudo sulla costa e sulla collina; 0 in mare."""
    step = (east - west) / side
    lon = west + (np.arange(side) + 0.5) * step
    lat = north - (np.arange(side) + 0.5) * step
    lon_grid, lat_grid = np.meshgrid(lon, lat)
    codes = np.where(lon_grid < 14.23, 10, 40).astype(np.uint8)
    codes[(lat_grid >= BARE_BAND[0]) & (lat_grid < BARE_BAND[1])] = 60
    codes[lon_grid >= HILL_LON] = 60
    codes[lat_grid < COAST_LAT] = 0
    codes[(lon_grid >= LAKE[0]) & (lon_grid < LAKE[2]) & (lat_grid >= LAKE[1]) & (lat_grid < LAKE[3])] = 80
    return codes


def terrain_height(lon, lat):
    """Quasi piano vicino al mare; a est di HILL_LON una parete (500 m in 300 m)."""
    return 45.0 + np.clip(lat - COAST_LAT, 0, None) * 2000.0 + np.clip(lon - HILL_LON, 0, None) * 600000.0


def make_database(folder):
    roots = {name: os.path.join(folder, name) for name in ("terreno", "acqua", "strade", "edifici")}
    west, south, east, north = BBOX

    # --- terreno: livello 12
    x0, y0, x1, y1 = tiling.tile_range_for_bbox(12, *BBOX)
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            bounds = tiling.tile_bounds(12, x, y)
            steps = np.linspace(0.0, tiling.tile_span_deg(12), 129)
            lon, lat = np.meshgrid(bounds.west + steps, bounds.north - steps)
            path = os.path.join(roots["terreno"], tileformat.tile_relative_path(12, x, y))
            tileformat.write_tile_atomic(path, tileformat.encode_tile(12, x, y, terrain_height(lon, lat).astype(np.float32), False))
    with open(os.path.join(roots["terreno"], "manifest.json"), "w") as handle:
        json.dump({"boundingBox": {"west": west, "south": south, "east": east, "north": north},
                   "levels": [{"level": 12}]}, handle)

    # --- acqua: livello 12, il mare a sud di COAST_LAT
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            bounds = tiling.tile_bounds(12, x, y)
            span = tiling.tile_span_deg(12)
            lat_pixels = bounds.north - (np.arange(256) + 0.5) / 256 * span
            distance = np.tile(((COAST_LAT - lat_pixels) / span * 256)[:, None], (1, 256))
            if not (distance > 0).any():
                continue
            surface = np.full((129, 129), 45.0, dtype=np.float32)
            tile = waterformat.WaterTile(12, x, y, waterclasses.TILE_SEA, surface, surface.copy(),
                                         waterformat.sdf_to_bytes(distance), np.zeros((256, 256), dtype=np.uint8))
            waterformat.write_tile_atomic(os.path.join(roots["acqua"], waterformat.tile_relative_path(12, x, y)),
                                          waterformat.encode_tile(tile))
    with open(os.path.join(roots["acqua"], "manifest.json"), "w") as handle:
        json.dump({"levels": [{"level": 12}]}, handle)

    # --- strade: livello 13; un'autostrada lungo ROAD_LAT, una galleria, un sentiero, una ferrovia
    motorway, path_class, rail = (roadclasses.BY_NAME[name].id for name in ("motorway", "path", "rail"))
    rx0, ry0, rx1, ry1 = tiling.tile_range_for_bbox(13, *BBOX)
    for y in range(ry0, ry1 + 1):
        for x in range(rx0, rx1 + 1):
            features = []
            bounds = tiling.tile_bounds(13, x, y)
            if bounds.south <= ROAD_LAT < bounds.north:
                _, v = vectorformat.lonlat_to_local(13, x, y, np.array([bounds.west]), np.array([ROAD_LAT]))
                v = int(round(v[0]))
                features.append(vectorformat.Feature(motorway, 0, 0, 110, np.array([[0, v], [16384, v]], dtype=np.int16)))
                features.append(vectorformat.Feature(motorway, roadclasses.FLAG_TUNNEL, 0, 110,
                                                     np.array([[0, v - 3000], [16384, v - 3000]], dtype=np.int16)))
                features.append(vectorformat.Feature(path_class, 0, 0, 15,
                                                     np.array([[0, v + 3000], [16384, v + 3000]], dtype=np.int16)))
                features.append(vectorformat.Feature(rail, 0, 0, 45, np.array([[8000, 0], [8000, 16384]], dtype=np.int16)))
            if features:
                vectorformat.write_tile_atomic(os.path.join(roots["strade"], vectorformat.tile_relative_path(13, x, y)),
                                               vectorformat.encode_tile(13, x, y, features))
    with open(os.path.join(roots["strade"], "manifest.json"), "w") as handle:
        json.dump({"levels": [{"level": 10}, {"level": 13}]}, handle)

    # --- edifici: livello 15; un capannone e una casa con il cortile
    def ring(lons, lats, level, x, y):
        return bldformat.quantize(level, x, y, np.array(lons), np.array(lats))

    buildings = {}
    shed = ([14.250, 14.252, 14.252, 14.250], [40.840, 40.840, 40.8415, 40.8415])
    house = ([14.260, 14.263, 14.263, 14.260], [40.840, 40.840, 40.843, 40.843])
    court = ([14.261, 14.261, 14.262, 14.262], [40.841, 40.842, 40.842, 40.841])
    outline_only = ([14.270, 14.273, 14.273, 14.270], [40.840, 40.840, 40.843, 40.843])
    for kind, outline, holes, flags in (("Industrial", shed, [], 0), ("House", house, [court], 0),
                                        ("Industrial", outline_only, [], bldclasses.FLAG_OUTLINE)):
        x, y = tiling.tile_for_lonlat(15, sum(outline[0]) / 4, sum(outline[1]) / 4)
        rings = [ring(*outline, 15, x, y)] + [ring(*hole, 15, x, y) for hole in holes]
        buildings.setdefault((x, y), []).append(bldformat.Building(
            bldclasses.BY_NAME[kind].id, 0, flags, 2, 80, 0, 0, (0, 0, 0), (0, 0, 0), 0, 0, rings))
    for (x, y), items in buildings.items():
        bldformat.write_file_atomic(bldformat.tile_path(roots["edifici"], 15, x, y),
                                    bldformat.encode_tile(bldformat.BuildingTile(15, x, y, items)))
    with open(os.path.join(roots["edifici"], "manifest.json"), "w") as handle:
        json.dump({"level": 15}, handle)
    return roots


class Build(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.mkdtemp()
        cls.roots = make_database(cls.folder)
        cls.output = os.path.join(cls.folder, "materiali")
        cls.calls = []

        def reader(*args):
            cls.calls.append(args)
            return synthetic_cover(*args)

        cls.reader = staticmethod(reader)
        cls.lines = []
        cls.result = matbuild.build(output=cls.output, terrain_root=cls.roots["terreno"], water_root=cls.roots["acqua"],
                                    roads_root=cls.roots["strade"], buildings_root=cls.roots["edifici"],
                                    level=LEVEL, min_level=MIN_LEVEL, cover_reader=reader, report=cls.lines.append)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.folder)

    def at(self, lon, lat):
        return matbuild.material_at(self.output, lon, lat)[0]

    def test_places(self):
        self.assertEqual(self.at(14.215, 40.79), M["Sea"], "a sud: il mare (WorldCover non lo sa: lo dice l'acqua)")
        self.assertEqual(self.at(14.222, 40.855), M["Forest"])
        self.assertEqual(self.at(14.25, 40.85), M["Crops"])
        self.assertEqual(self.at(14.210, 40.848), M["FreshWater"], "il lago di WorldCover")
        self.assertEqual(self.at(14.245, ROAD_LAT), M["Asphalt"], "l'autostrada")
        self.assertEqual(self.at(14.2512, 40.8408), M["RoofMetal"], "il capannone")
        self.assertEqual(self.at(14.2601, 40.8401), M["RoofTiles"], "la casa")
        self.assertEqual(self.at(14.2615, 40.8415), M["Crops"], "il cortile della casa")
        self.assertEqual(self.at(14.24, 40.8165), M["Sand"], "il suolo nudo sulla costa, basso")
        self.assertEqual(self.at(14.295, 40.85), M["Rock"], "il suolo nudo sulla parete")

    def test_road_width(self):
        # L'autostrada e' larga 11 m: a 30 m dall'asse non c'e' piu' asfalto (pixel da ~9,5 m al livello 13).
        offset = 30.0 / 111132.0
        self.assertEqual(self.at(14.245, ROAD_LAT), M["Asphalt"])
        self.assertNotEqual(self.at(14.245, ROAD_LAT + offset), M["Asphalt"])
        self.assertNotEqual(self.at(14.245, ROAD_LAT - offset), M["Asphalt"])

    def test_outline_buildings_are_skipped(self):
        self.assertEqual(self.at(14.2715, 40.8415), M["Crops"], "il contorno con le parti non si disegna")

    def test_heights_follow_the_terrain(self):
        layers = matbuild.Layers(terrain=self.roots["terreno"])
        x, y = tiling.tile_for_lonlat(LEVEL, 14.25, 40.85)
        heights = layers.heights(LEVEL, x, y)
        lon, lat = matbuild.Layers.pixel_centres(LEVEL, x, y)
        expected = terrain_height(lon[np.newaxis, :], lat[:, np.newaxis])
        self.assertLess(float(np.max(np.abs(heights - expected))), 0.5, "le quote del terreno, nel verso giusto")

    def test_skipped_lines(self):
        # La galleria e il sentiero sono a +-3000 unita' (~400 m) dall'autostrada: li' niente asfalto.
        span = tiling.tile_span_deg(13)
        offset = 3000 / 16384 * span
        self.assertNotIn(self.at(14.245, ROAD_LAT - offset), (M["Asphalt"], M["Unpaved"]), "il sentiero")
        self.assertNotIn(self.at(14.245, ROAD_LAT + offset), (M["Asphalt"],), "la galleria")

    def test_verify_and_manifest(self):
        lines = []
        self.assertEqual(matbuild.verify(self.output, report=lines.append), 0, lines)
        manifest = matformat.read_manifest(self.output)
        self.assertEqual(manifest["datasetKind"], "materials")
        self.assertEqual((manifest["minLevel"], manifest["maxLevel"]), (MIN_LEVEL, LEVEL))
        self.assertEqual(len(manifest["materials"]), matclasses.COUNT)
        self.assertAlmostEqual(sum(manifest["cover"].values()), 1.0, places=2)
        self.assertIn("Asphalt", manifest["cover"])
        self.assertEqual(sorted(manifest["sources"]["layers"]), ["buildings", "roads", "terrain", "water"])

    def test_resume(self):
        before = len(self.calls)
        matbuild.build(output=self.output, terrain_root=self.roots["terreno"], water_root=self.roots["acqua"],
                       roads_root=self.roots["strade"], buildings_root=self.roots["edifici"],
                       level=LEVEL, min_level=MIN_LEVEL, cover_reader=self.reader, report=lambda _: None)
        self.assertEqual(len(self.calls), before, "i blocchi fatti non si rifanno")
        # Con meno strati e' un altro strato: si rifa' (e poi si rifa' com'era, per gli altri test).
        matbuild.build(output=self.output, terrain_root=self.roots["terreno"], level=LEVEL, min_level=MIN_LEVEL,
                       cover_reader=self.reader, report=lambda _: None)
        self.assertGreater(len(self.calls), before)
        self.assertEqual(self.at(14.245, ROAD_LAT), M["Crops"], "senza strade, niente asfalto")
        matbuild.build(output=self.output, terrain_root=self.roots["terreno"], water_root=self.roots["acqua"],
                       roads_root=self.roots["strade"], buildings_root=self.roots["edifici"],
                       level=LEVEL, min_level=MIN_LEVEL, cover_reader=self.reader, force=True, report=lambda _: None)
        self.assertEqual(self.at(14.245, ROAD_LAT), M["Asphalt"])


class Pyramid(unittest.TestCase):
    def test_uniform_tiles_are_not_repeated(self):
        folder = tempfile.mkdtemp()
        try:
            roots = make_database(folder)
            output = os.path.join(folder, "bosco")
            forest = lambda west, south, east, north, side: np.full((side, side), 10, dtype=np.uint8)  # noqa: E731
            matbuild.build(output=output, terrain_root=roots["terreno"], level=LEVEL, min_level=MIN_LEVEL,
                           cover_reader=forest, report=lambda _: None)
            manifest = matformat.read_manifest(output)
            counts = {item["level"]: item["tile_count"] for item in manifest["levels"]}
            x0, y0, x1, y1 = tiling.tile_range_for_bbox(LEVEL, *BBOX)
            total = (x1 - x0 + 1) * (y1 - y0 + 1)
            # Restano solo quelle del bordo: la madre ha anche pixel fuori dall'area (NoData), non e' uniforme.
            self.assertLess(counts[LEVEL], total, "tutto bosco: le tile fini uniformi uguali alla madre non si scrivono")
            self.assertGreater(counts[MIN_LEVEL], 0)
            levels = []
            for lon in np.linspace(BBOX[0] + 0.001, BBOX[2] - 0.001, 7):
                for lat in np.linspace(BBOX[1] + 0.001, BBOX[3] - 0.001, 7):
                    material, level = matbuild.material_at(output, lon, lat)
                    self.assertEqual(material, M["Forest"])
                    levels.append(level)
            self.assertLess(min(levels), LEVEL, "dentro l'area il bosco lo dice una tile piu' grossolana")
            self.assertEqual(matbuild.verify(output, report=lambda _: None), 0)
        finally:
            shutil.rmtree(folder)


class WholeBlock(unittest.TestCase):
    def test_a_uniform_block_is_kept(self):
        """Un blocco intero tutto bosco: le sue tile fini non ci sono, ma quella del blocco si'."""
        folder = tempfile.mkdtemp()
        try:
            roots = make_database(folder)
            output = os.path.join(folder, "bosco")
            x, y = tiling.tile_for_lonlat(8, 14.25, 40.83)
            bounds = tiling.tile_bounds(8, x, y)
            forest = lambda west, south, east, north, side: np.full((side, side), 10, dtype=np.uint8)  # noqa: E731
            matbuild.build(output=output, terrain_root=roots["terreno"], level=12, min_level=8, cover_reader=forest,
                           bbox=(bounds.west + 1e-9, bounds.south + 1e-9, bounds.east - 1e-9, bounds.north - 1e-9),
                           report=lambda _: None)
            counts = {item["level"]: item["tile_count"] for item in matformat.read_manifest(output)["levels"]}
            self.assertEqual(counts[12], 0)
            self.assertEqual(counts[8], 1)
            self.assertEqual(matbuild.material_at(output, 14.25, 40.83), (M["Forest"], 8))
        finally:
            shutil.rmtree(folder)


if __name__ == "__main__":
    unittest.main()
