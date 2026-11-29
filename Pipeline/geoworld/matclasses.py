"""
I materiali del suolo, per i sensori: che cosa c'e' in ogni punto, e come si
comporta all'infrarosso, nel vicino infrarosso dei visori notturni e al radar.

PERCHE' UNO STRATO A PARTE
--------------------------
L'ortofoto dice di che COLORE e' un punto alla luce del giorno. Un sensore
vuole sapere di che cosa e' fatto: alle 3 di notte, all'infrarosso termico,
una strada d'asfalto e' piu' calda del prato accanto (ha accumulato il sole),
un tetto di lamiera e' freddissimo (riflette il cielo: ha un'emissivita'
bassa), un fiume e' tiepido (l'acqua cambia temperatura piano). Nel vicino
infrarosso dei visori notturni gli alberi sono chiari (la clorofilla riflette
oltre i 700 nm), l'asfalto scuro. Al radar le citta' brillano (gli spigoli dei
palazzi rimandano l'onda indietro) e l'acqua calma e' nera.

Per questo ogni pixel ha un MATERIALE, e ogni materiale le sue proprieta'.

DA DOVE VIENE IL MATERIALE
--------------------------
Da quello che il database ha gia', nell'ordine (chi viene dopo copre):

  1. ESA WorldCover (10 m): bosco, arbusti, prato, campi, costruito, suolo
     nudo, neve, acqua, zone umide, muschi;
  2. il TERRENO: il suolo nudo ripido (o in alta montagna) e' roccia;
  3. l'ACQUA del database: mare e acque interne, con la stessa riva che si
     disegna; il suolo nudo vicino al mare e in basso e' sabbia;
  4. le STRADE: asfalto, sterrato, massicciata delle ferrovie, piste;
  5. gli EDIFICI: il tetto, dalla classe e dalla forma (tegole, piano,
     lamiera).

Cosi' il sensore vede la stessa costa, le stesse strade e gli stessi palazzi
che si vedono a occhio nudo: e' la CORRELAZIONE fra canali, che un simulatore
chiede sempre.

I VALORI
--------
Sono valori TIPICI di letteratura (tabelle di emissivita' 8-14 um, albedo,
riflettanza a ~850 nm, proprieta' termiche, retrodiffusione in banda X a ~35
gradi), arrotondati: servono a dare a ogni materiale il comportamento giusto
RISPETTO agli altri, non a sostituire una misura. Vanno tarati con le
immagini di un sensore vero. Un esempio di quanto variano: la lamiera zincata
nuova ha emissivita' ~0,1, ossidata ~0,3, verniciata ~0,9; qui 0,35.

I NUMERI SONO UN CONTRATTO con il C++ (GeoTiles/Public/Tiles/MaterialClasses.h):
stanno nelle tile su disco. tests/test_materials.py legge l'header e
confronta ogni numero e ogni proprieta' con questa tabella.
"""

from __future__ import annotations

from dataclasses import dataclass

import numpy as np

from . import bldclasses, roadclasses

#: Versione delle regole: entra nel manifest; se cambia, lo strato si rifa'.
RULES_VERSION = 1


@dataclass(frozen=True)
class Material:
    id: int
    name: str                 # il nome dell'enum C++ (EMaterialClass)
    description: str
    emissivity: float         # infrarosso termico, 8-14 um
    albedo: float             # riflettanza solare, banda larga
    nir: float                # riflettanza nel vicino infrarosso (~850 nm: i visori notturni)
    conductivity: float       # W/(m K); per l'acqua quella EFFICACE (il rimescolamento)
    density: float            # kg/m3
    heat_capacity: float      # J/(kg K)
    layer_m: float            # spessore dello strato che scalda (0 = suolo profondo)
    evaporation: float        # 0..1: quanta acqua puo' evaporare (raffredda di giorno)
    radar_db: float           # retrodiffusione in banda X, ~35 gradi, dB

    @property
    def thermal_inertia(self) -> float:
        """sqrt(k rho c), J/(m2 K s^0.5): quanto la superficie resiste a cambiare temperatura."""
        return (self.conductivity * self.density * self.heat_capacity) ** 0.5


# Il numero (primo campo) e' il contratto con MaterialClasses.h: NON rinumerare.
MATERIALS = [
    Material(0, "NoData", "fuori dalla mappa, o la mappa non lo sa",
             0.95, 0.15, 0.20, 1.0, 2000.0, 900.0, 0.0, 0.00, -15.0),
    Material(1, "Sea", "mare",
             0.98, 0.06, 0.02, 100.0, 1025.0, 3990.0, 0.0, 1.00, -22.0),
    Material(2, "FreshWater", "laghi, fiumi, canali",
             0.98, 0.06, 0.02, 30.0, 1000.0, 4186.0, 0.0, 1.00, -22.0),
    Material(3, "Asphalt", "asfalto: strade, piazzali, piste",
             0.95, 0.08, 0.10, 0.75, 2300.0, 920.0, 0.0, 0.00, -20.0),
    Material(4, "Concrete", "cemento, lastricato",
             0.92, 0.30, 0.35, 1.40, 2300.0, 880.0, 0.0, 0.00, -15.0),
    Material(5, "Unpaved", "sterrato, ghiaia, carrareccia",
             0.93, 0.20, 0.28, 0.70, 1800.0, 840.0, 0.0, 0.05, -12.0),
    Material(6, "Ballast", "massicciata delle ferrovie (con i binari)",
             0.90, 0.18, 0.25, 0.90, 1700.0, 840.0, 0.0, 0.00, -8.0),
    Material(7, "RoofTiles", "tetto di tegole (laterizio)",
             0.91, 0.30, 0.45, 0.80, 1900.0, 840.0, 0.02, 0.00, -6.0),
    Material(8, "RoofFlat", "tetto piano: cemento, guaina, ghiaietto",
             0.92, 0.20, 0.25, 1.00, 2000.0, 900.0, 0.20, 0.00, -8.0),
    Material(9, "RoofMetal", "tetto di lamiera: capannoni, stalle, pensiline",
             0.35, 0.45, 0.45, 50.0, 7800.0, 450.0, 0.001, 0.00, 3.0),
    Material(10, "Urban", "costruito misto: cortili, piazze, vie strette",
             0.93, 0.15, 0.20, 1.00, 2100.0, 880.0, 0.0, 0.05, -3.0),
    Material(11, "Forest", "bosco",
             0.98, 0.12, 0.40, 0.40, 900.0, 2500.0, 0.05, 0.80, -8.0),
    Material(12, "Shrubs", "arbusti, macchia",
             0.97, 0.15, 0.30, 0.40, 1200.0, 2000.0, 0.05, 0.50, -10.0),
    Material(13, "Grass", "prato, pascolo",
             0.98, 0.22, 0.45, 0.80, 1500.0, 1500.0, 0.0, 0.60, -13.0),
    Material(14, "Crops", "campi coltivati",
             0.97, 0.20, 0.45, 0.80, 1500.0, 1400.0, 0.0, 0.60, -11.0),
    Material(15, "BareSoil", "suolo nudo",
             0.93, 0.20, 0.30, 0.60, 1600.0, 850.0, 0.0, 0.15, -14.0),
    Material(16, "Rock", "roccia",
             0.91, 0.25, 0.30, 2.50, 2600.0, 800.0, 0.0, 0.00, -9.0),
    Material(17, "Sand", "sabbia, spiaggia",
             0.92, 0.35, 0.45, 0.30, 1600.0, 800.0, 0.0, 0.02, -18.0),
    Material(18, "Snow", "neve e ghiaccio perenni",
             0.99, 0.75, 0.80, 0.20, 300.0, 2090.0, 0.0, 0.00, -12.0),
    Material(19, "Wetland", "zona umida",
             0.98, 0.12, 0.30, 1.20, 1900.0, 1500.0, 0.0, 0.90, -12.0),
    Material(20, "Moss", "muschi e licheni (alta quota)",
             0.97, 0.15, 0.30, 0.50, 1200.0, 1500.0, 0.0, 0.40, -12.0),
]

BY_NAME = {material.name: material for material in MATERIALS}
BY_ID = {material.id: material for material in MATERIALS}
COUNT = len(MATERIALS)

NO_DATA = BY_NAME["NoData"].id
SEA = BY_NAME["Sea"].id
FRESH_WATER = BY_NAME["FreshWater"].id
WATER = (SEA, FRESH_WATER)

# --- Le regole -------------------------------------------------------------------

#: WorldCover (il codice) -> materiale.
WORLDCOVER = {
    0: "NoData", 10: "Forest", 20: "Shrubs", 30: "Grass", 40: "Crops", 50: "Urban", 60: "BareSoil",
    70: "Snow", 80: "FreshWater", 90: "Wetland", 95: "Wetland", 100: "Moss",
}

#: Suolo nudo che diventa roccia: piu' ripido di cosi' (gradi), o piu' in alto (m sull'ellissoide).
ROCK_SLOPE_DEG = 30.0
ROCK_HEIGHT_M = 2200.0
#: Suolo nudo che diventa sabbia: a meno di tanti metri dal mare e piu' in basso di tanto.
SAND_DISTANCE_M = 150.0
SAND_HEIGHT_M = 60.0          # ellissoidico: in Italia il geoide sta a ~40-50 m

#: Strade: la classe (roadclasses) -> materiale. Le classi che non ci sono non si disegnano
#: (i sentieri: 1,5 m su pixel da 5 m dipingerebbero le montagne di ghiaia).
ROAD = {
    "motorway": "Asphalt", "trunk": "Asphalt", "primary": "Asphalt", "secondary": "Asphalt",
    "tertiary": "Asphalt", "unclassified": "Asphalt", "residential": "Asphalt", "living_street": "Asphalt",
    "service": "Asphalt", "pedestrian": "Concrete", "track": "Unpaved",
    "rail": "Ballast", "light_rail": "Ballast", "rail_service": "Ballast",
    "runway": "Asphalt", "taxiway": "Asphalt",
}
#: Una strada sterrata (FLAG_UNPAVED); una pista sterrata e' d'erba.
ROAD_UNPAVED = "Unpaved"
RUNWAY_UNPAVED = "Grass"

#: Edifici: la classe (bldclasses) -> il tetto quando la forma non lo dice.
ROOF_BY_CLASS = {
    "Other": "RoofTiles", "House": "RoofTiles", "Apartments": "RoofTiles", "Commercial": "RoofFlat",
    "Industrial": "RoofMetal", "Religious": "RoofTiles", "Civic": "RoofFlat", "Agricultural": "RoofMetal",
    "Small": "RoofFlat", "Roof": "RoofMetal", "Tower": "RoofTiles", "Historic": "RoofTiles",
}
#: Le classi con il tetto di lamiera anche quando e' piano.
METAL_EVEN_IF_FLAT = ("Industrial", "Agricultural", "Roof")

#: Chi vince quando si riduce la risoluzione e due materiali sono pari:
#: quelli che un sensore nota di piu' (l'acqua, le strade, i tetti).
PRIORITY = [
    "Sea", "FreshWater", "Asphalt", "RoofMetal", "Concrete", "Ballast", "RoofFlat", "RoofTiles", "Urban",
    "Unpaved", "Sand", "Snow", "Rock", "Forest", "Wetland", "Crops", "Grass", "Shrubs", "BareSoil", "Moss",
    "NoData",
]


def worldcover_lookup() -> np.ndarray:
    """256 voci: codice WorldCover -> materiale (NoData per i codici sconosciuti)."""
    table = np.full(256, NO_DATA, dtype=np.uint8)
    for code, name in WORLDCOVER.items():
        table[code] = BY_NAME[name].id
    return table


def road_material(class_id: int, flags: int) -> int | None:
    """Il materiale di una linea della Fase 8; None = non si disegna (sentieri, gallerie)."""
    if flags & roadclasses.FLAG_TUNNEL:
        return None
    road_class = roadclasses.BY_ID.get(class_id)
    if road_class is None or road_class.name not in ROAD:
        return None
    if flags & roadclasses.FLAG_UNPAVED:
        return BY_NAME[RUNWAY_UNPAVED if road_class.kind == "pista" else ROAD_UNPAVED].id
    return BY_NAME[ROAD[road_class.name]].id


def roof_material(building_class: int, roof_shape: int) -> int:
    """Il materiale del tetto di un edificio della Fase 10."""
    names = {item.id: item.name for item in bldclasses.CLASSES}
    class_name = names.get(building_class, "Other")
    if roof_shape == bldclasses.ROOF_SHAPES["Flat"] and class_name not in METAL_EVEN_IF_FLAT:
        return BY_NAME["RoofFlat"].id
    return BY_NAME[ROOF_BY_CLASS.get(class_name, "RoofTiles")].id


def priority_table() -> np.ndarray:
    """256 voci: materiale -> rango (piu' alto vince a parita'). NoData il piu' basso."""
    rank = np.zeros(256, dtype=np.int16)
    for position, name in enumerate(reversed(PRIORITY)):
        rank[BY_NAME[name].id] = position
    return rank


def check_tables() -> None:
    """Le tabelle si riferiscono a materiali e classi che esistono (lo chiamano i test)."""
    assert [material.id for material in MATERIALS] == list(range(COUNT))
    assert sorted(PRIORITY) == sorted(BY_NAME), "PRIORITY deve elencare ogni materiale una volta"
    for name in list(WORLDCOVER.values()) + list(ROAD.values()) + list(ROOF_BY_CLASS.values()):
        assert name in BY_NAME, name
    for road in ROAD:
        assert road in roadclasses.BY_NAME, road
    for building in ROOF_BY_CLASS:
        assert building in bldclasses.BY_NAME, building
