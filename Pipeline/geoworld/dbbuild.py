"""
Il database in un comando: `geoworld database <profilo>`.

Scarica tutto quello che serve e costruisce tutti gli strati, nell'ordine
giusto, per un'area: un esempio piccolo per vedere che funziona, una regione,
l'Italia intera, o un riquadro qualsiasi.

    dati (scaricati una volta, condivisi fra i database)
      copernicus/  Copernicus DEM GLO-30 (o i tuoi, --dem: TINITALY, DTED)
      osm/         l'estratto OpenStreetMap di Geofabrik
      mare/        i poligoni del mare (osmdata.openstreetmap.de)
      worldcover/  ESA WorldCover 10 m
      sentinel/    le scene Sentinel-2, senza nuvole (per profilo)

    il database (dataset/<profilo>)
      terreno/ ortofoto/ strade/ acqua/ vegetazione/ edifici/ materiali/
      database.json   gli strati, l'area, le fonti: geo.Database.Open lo legge
      LEGGIMI.txt, ATTRIBUZIONI.txt, stato.json, log.txt

DUE FASI, che si possono lanciare separate (due bat):

  scarica     (scarica-database.bat) i dati di partenza. Rilanciandola si
              riscarica solo quello che e' CAMBIATO sul server (l'estratto
              OpenStreetMap e i poligoni del mare cambiano ogni giorno: si
              confrontano le intestazioni HTTP con quelle dello scaricamento
              precedente); il resto (DEM, WorldCover, le scene Sentinel-2 di un
              anno) non cambia, e se c'e' non si tocca;
  costruisci  (costruisci-database.bat) gli strati. Ogni strato ricorda con
              che ingressi e' stato fatto (stato.json): se non sono cambiati si
              salta, se sono cambiati si rifa' DA CAPO, e con lui chi ci si
              appoggia (un nuovo OpenStreetMap rifa' strade, acqua, edifici e
              materiali; il terreno no). Interrotto, riparte da dove era.

GLI STADI sono quelli dei comandi che esistono gia' (fetch, build, build-roads,
...), chiamati con gli argomenti giusti. --redo rifa' uno strato da capo,
--only fa solo alcuni stadi, --skip toglie uno strato.

PRIMA DI TUTTO IL PIANO: l'area, cosa si scarica e quanto pesa (stime),
quanto spazio servira' su disco. Con --dry-run ci si ferma li'.
"""

from __future__ import annotations

import datetime
import glob
import json
import math
import os
import shutil
import sys
import time
import urllib.error
import urllib.request
from dataclasses import dataclass, field
from typing import Callable

from . import fetch as fetch_dem
from . import fetchimagery, fetchosm, tiling

DATABASE_FORMAT = 1

# =============================================================================
#  I profili
# =============================================================================


@dataclass(frozen=True)
class Profile:
    name: str
    description: str
    bbox: tuple[float, float, float, float]
    osm_area: str                      # una voce di fetchosm.AREAS
    sea: bool = True                   # l'area tocca il mare
    imagery_area: str | None = None    # un contorno di fetchimagery (per non scaricare il mare)
    notes: str = ""
    land: float = 1.0                  # quanto del riquadro e' terra (per le stime: il mare costa quasi niente)


PROFILES = {
    "esempio": Profile(
        "esempio", "Golfo di Napoli: mare, Vesuvio, citta', porto, aeroporto, campi Flegrei (~35 x 21 km)",
        (14.05, 40.74, 14.46, 40.93), "sud",
        notes="il primo da provare: ha tutti gli strati in poco spazio", land=0.6),
    "torino": Profile(
        "torino", "Torino e Caselle: la citta', il Po, la collina, l'aeroporto (~24 x 27 km)",
        (7.50, 44.98, 7.80, 45.22), "nord-ovest", sea=False,
        notes="l'area delle prove su Torino, allargata fino all'aeroporto"),
    "nord-ovest": Profile(
        "nord-ovest", "Piemonte, Valle d'Aosta, Liguria, Lombardia",
        (6.60, 43.70, 10.60, 46.70), "nord-ovest",
        notes="dentro il riquadro anche un po' di Francia e di Svizzera: terreno e ortofoto si', strade no", land=0.9),
    "nord-est": Profile(
        "nord-est", "Trentino-Alto Adige, Veneto, Friuli-Venezia Giulia, Emilia-Romagna",
        (9.20, 43.70, 13.95, 47.10), "nord-est",
        notes="dentro il riquadro anche un po' di Austria e di Slovenia", land=0.85),
    "centro": Profile(
        "centro", "Toscana, Umbria, Marche, Lazio (con l'arcipelago toscano e le Pontine)",
        (9.60, 40.75, 14.05, 44.50), "centro", land=0.45),
    "sud": Profile(
        "sud", "Abruzzo, Molise, Campania, Puglia, Basilicata, Calabria",
        (13.00, 37.90, 18.60, 42.95), "sud", land=0.3),
    "sicilia": Profile(
        "sicilia", "Sicilia con le isole minori (Eolie, Egadi, Pantelleria, Pelagie)",
        (11.90, 35.45, 15.70, 38.85), "isole",
        notes="dentro il riquadro anche Malta: terreno e ortofoto si', strade no", land=0.25),
    "sardegna": Profile(
        "sardegna", "Sardegna con le isole minori",
        (8.10, 38.80, 9.90, 41.35), "isole", land=0.55),
    "italia": Profile(
        "italia", "l'Italia intera, con le isole",
        (6.60, 35.40, 18.60, 47.10), "italia", imagery_area="italia",
        notes="giorni di lavoro e decine di GB: prova prima l'esempio", land=0.3),
}

# =============================================================================
#  Le stime (per il piano: ordini di grandezza, non promesse)
# =============================================================================

#: MB scaricati: una tile del Copernicus da 1 grado, un file WorldCover da 3 gradi,
#: una scena Sentinel-2 da 100 km (TCI + SCL), i poligoni del mare.
EST_DEM_TILE_MB = 25.0
EST_WORLDCOVER_FILE_MB = 120.0
EST_SENTINEL_SCENE_MB = 240.0
EST_SEA_MB = 850.0
EST_OSM_MB = {"italia": 2000.0, "nord-ovest": 600.0, "nord-est": 500.0, "centro": 420.0,
              "sud": 380.0, "isole": 230.0}
#: MB su disco per 1000 km2 di area, strato per strato (con le piramidi), e gli intermedi.
EST_LAYER_MB_PER_1000KM2 = {"terreno": 4.0, "ortofoto": 9.0, "strade": 3.0, "acqua": 1.5,
                            "vegetazione": 2.5, "edifici": 6.0, "materiali": 9.0}
EST_WORK_MB_PER_1000KM2 = 25.0

LAYERS = ("terreno", "ortofoto", "strade", "acqua", "vegetazione", "edifici", "materiali")
OPTIONAL_LAYERS = ("ortofoto", "strade", "acqua", "vegetazione", "edifici", "materiali")

DOWNLOAD_STAGES = ("dem", "osm", "mare", "worldcover", "immagini")
BUILD_STAGES = ("terreno", "ortofoto", "strade", "acqua", "vegetazione", "edifici", "materiali",
                "verifica", "manifest")
STAGES = DOWNLOAD_STAGES + BUILD_STAGES
PHASES = {"tutto": STAGES, "scarica": DOWNLOAD_STAGES, "costruisci": BUILD_STAGES}

#: Quale strato serve a quale stadio (per --skip).
STAGE_LAYER = {"immagini": "ortofoto", "ortofoto": "ortofoto", "strade": "strade", "acqua": "acqua",
               "vegetazione": "vegetazione", "edifici": "edifici", "materiali": "materiali"}


def bbox_area_km2(bbox: tuple[float, float, float, float]) -> float:
    west, south, east, north = bbox
    radius = 6371.0
    return (radius ** 2 * math.radians(east - west)
            * abs(math.sin(math.radians(north)) - math.sin(math.radians(south))))


# =============================================================================
#  Le opzioni e i percorsi
# =============================================================================


@dataclass
class Options:
    profile: Profile
    output: str
    data: str
    jobs: int = max(1, (os.cpu_count() or 2) // 2)
    skip: tuple = ()
    dem: list | None = None                 # i tuoi DEM (glob)
    dem_vertical_crs: str = "EPSG:3855"
    imagery_input: list | None = None       # le tue ortofoto (glob o @elenco)
    year: int = 2024
    months: tuple = (6, 7, 8)
    terrain_max_level: int | None = None
    materials_level: int = 14
    bathymetry: str | None = None
    update: bool = True                     # controlla se i dati sul server sono cambiati

    @property
    def bbox(self) -> tuple[float, float, float, float]:
        return self.profile.bbox

    def wants(self, layer: str) -> bool:
        return layer not in self.skip

    def path(self, *parts: str) -> str:
        return os.path.join(self.output, *parts)

    def data_path(self, *parts: str) -> str:
        return os.path.join(self.data, *parts)

    def osm_file(self) -> str:
        return self.data_path("osm", os.path.basename(fetchosm.AREAS[self.profile.osm_area][0]))

    def sea_file(self) -> str:
        return self.data_path("mare", os.path.basename(fetchosm.WATER_POLYGONS_URL))

    def sentinel_dir(self) -> str:
        """Per profilo, anno e mesi: scene di un altro anno sono un'altra cartella (e un altro strato)."""
        months = "-".join(str(month) for month in self.months)
        return self.data_path("sentinel", f"{self.profile.name}_{self.year}_m{months}")

    def dem_files(self) -> list[str]:
        """I file del DEM per l'area: i tuoi, o le tile Copernicus che coprono il riquadro."""
        if self.dem:
            files = []
            for pattern in self.dem:
                files.extend(sorted(glob.glob(pattern, recursive=True)))
            return files
        references = fetch_dem.tiles_for_bbox(30, self.bbox)
        return [path for path in (self.data_path("copernicus", reference.filename) for reference in references)
                if os.path.exists(path)]

    def worldcover_names(self) -> list[str]:
        from . import vegbuild
        return vegbuild.worldcover_tile_names(*self.bbox)

    def fingerprint(self) -> dict:
        """Cosa definisce il database: se cambia, la cartella e' di un altro database."""
        return {"profile": self.profile.name, "bbox": list(self.bbox), "osm": self.profile.osm_area,
                "dem": sorted(self.dem) if self.dem else "copernicus-30",
                "terrainMaxLevel": self.terrain_max_level, "materialsLevel": self.materials_level}


# =============================================================================
#  Il piano
# =============================================================================


def _remote_size(url: str, timeout: float = 15.0) -> float | None:
    try:
        request = urllib.request.Request(url, method="HEAD")
        with urllib.request.urlopen(request, timeout=timeout) as response:
            size = response.headers.get("Content-Length")
            return int(size) / 1e6 if size else None
    except (urllib.error.URLError, OSError, ValueError):
        return None


@dataclass
class Plan:
    area_km2: float
    downloads: list = field(default_factory=list)     # (cosa, MB da scaricare, MB che restano, gia' presente)
    disk_mb: float = 0.0
    layers_mb: dict = field(default_factory=dict)

    @property
    def download_mb(self) -> float:
        return sum(size for _, size, _, present in self.downloads if not present)

    @property
    def kept_mb(self) -> float:
        return sum(kept for _, _, kept, _ in self.downloads)


def make_plan(options: Options, *, online: bool = True) -> Plan:
    area = bbox_area_km2(options.bbox)
    plan = Plan(area)
    west, south, east, north = options.bbox

    if options.dem:
        plan.downloads.append(("DEM: i tuoi file", 0.0, 0.0, True))
    else:
        references = fetch_dem.tiles_for_bbox(30, options.bbox)
        present = sum(1 for reference in references if os.path.exists(options.data_path("copernicus", reference.filename)))
        size = len(references) * EST_DEM_TILE_MB
        plan.downloads.append((f"Copernicus DEM GLO-30: al massimo {len(references)} tile da 1 grado "
                               "(quelle tutte in mare non esistono)",
                               size - present * EST_DEM_TILE_MB, size, present == len(references)))

    osm_path = options.osm_file()
    size = None if os.path.exists(osm_path) or not online else _remote_size(fetchosm.url_for(options.profile.osm_area))
    size = size or EST_OSM_MB.get(options.profile.osm_area, 500.0)
    plan.downloads.append((f"OpenStreetMap: {os.path.basename(osm_path)} (Geofabrik)", size, size,
                           os.path.exists(osm_path)))

    if options.profile.sea and options.wants("acqua"):
        plan.downloads.append(("i poligoni del mare (osmdata.openstreetmap.de, il mondo intero)", EST_SEA_MB,
                               EST_SEA_MB, os.path.exists(options.sea_file())))

    if options.wants("vegetazione") or options.wants("materiali"):
        names = options.worldcover_names()
        present = sum(1 for name in names if os.path.exists(options.data_path("worldcover", _worldcover_file(name))))
        plan.downloads.append((f"ESA WorldCover 10 m: al massimo {len(names)} file da 3 gradi",
                               (len(names) - present) * EST_WORLDCOVER_FILE_MB, len(names) * EST_WORLDCOVER_FILE_MB,
                               present == len(names)))

    if options.wants("ortofoto") and not options.imagery_input:
        if options.profile.imagery_area == "italia":
            squares = 90                       # il contorno della penisola (fetchimagery): ~90 quadrati
        else:
            width_km = (east - west) * 111.0 * math.cos(math.radians(0.5 * (south + north)))
            squares = int(math.ceil((width_km / 100.0 + 1.0) * ((north - south) * 111.0 / 100.0 + 1.0)))
        done = os.path.exists(os.path.join(options.sentinel_dir(), fetchimagery.ORDER_FILENAME))
        # Per ogni quadrato la scena migliore piu' due di riempimento (le nuvole); restano quelle senza nuvole.
        plan.downloads.append((f"Sentinel-2: ~{squares} quadrati da 100 km, tre scene ciascuno (si tolgono le nuvole)",
                               squares * 3 * EST_SENTINEL_SCENE_MB, squares * EST_SENTINEL_SCENE_MB, done))

    land = area * options.profile.land
    for layer in LAYERS:
        if layer == "terreno" or options.wants(layer):
            plan.layers_mb[layer] = EST_LAYER_MB_PER_1000KM2[layer] * land / 1000.0
    plan.disk_mb = plan.kept_mb + sum(plan.layers_mb.values()) + EST_WORK_MB_PER_1000KM2 * land / 1000.0
    return plan


def report_plan(options: Options, plan: Plan, report: Callable[[str], None]) -> None:
    west, south, east, north = options.bbox
    report(f"Database   : {options.profile.name} -- {options.profile.description}")
    if options.profile.notes:
        report(f"             ({options.profile.notes})")
    report(f"Area       : ovest {west} sud {south} est {east} nord {north}, ~{plan.area_km2:,.0f} km2 di riquadro, "
           f"~{plan.area_km2 * options.profile.land:,.0f} di terra (stima)")
    report(f"Cartella   : {os.path.abspath(options.output)}")
    report(f"Dati       : {os.path.abspath(options.data)}")
    skipped = [layer for layer in OPTIONAL_LAYERS if not options.wants(layer)]
    report(f"Strati     : {', '.join(layer for layer in LAYERS if layer == 'terreno' or options.wants(layer))}"
           + (f"  (senza: {', '.join(skipped)})" if skipped else ""))
    report("")
    report("Da scaricare (stime):")
    for what, size, _, present in plan.downloads:
        amount = "gia' presente" if present else f"{size:8,.0f} MB"
        report(f"  {amount:>13}   {what}")
    report(f"  totale ~{plan.download_mb / 1000.0:.1f} GB")
    report("")
    report("Su disco alla fine (stime, con gli scaricati e gli intermedi):")
    for layer, size in plan.layers_mb.items():
        report(f"  {size:8,.0f} MB   {layer}")
    report(f"  totale ~{plan.disk_mb / 1000.0:.1f} GB")


def check_space(options: Options, plan: Plan, report: Callable[[str], None], phase: str = "tutto") -> bool:
    """C'e' posto? Gli scaricati vanno nella cartella dei dati, gli strati in quella del database (anche su dischi diversi)."""
    ok = True
    needs = []
    if phase in ("tutto", "scarica"):
        needs.append((options.data, plan.download_mb, "da scaricare"))
    if phase in ("tutto", "costruisci"):
        needs.append((options.output, sum(plan.layers_mb.values())
                      + EST_WORK_MB_PER_1000KM2 * plan.area_km2 * options.profile.land / 1000.0,
                      "per gli strati e gli intermedi"))
    for folder, needed_mb, what in needs:
        os.makedirs(folder, exist_ok=True)
        free_mb = shutil.disk_usage(folder).free / 1e6
        needed = needed_mb * 1.2
        report(f"Spazio libero in {os.path.abspath(folder)}: {free_mb / 1000.0:.1f} GB "
               f"(ne servono ~{needed / 1000.0:.1f} {what})")
        ok = ok and free_mb >= needed
    return ok


# =============================================================================
#  Gli stadi
# =============================================================================


class StageFailed(RuntimeError):
    pass


def _run_cli(argv: list[str], report: Callable[[str], None]) -> None:
    from . import cli
    report("  > geoworld " + " ".join(f'"{arg}"' if " " in arg else arg for arg in argv))
    code = cli.main(argv)
    if code != 0:
        raise StageFailed(f"'geoworld {argv[0]}' e' finito con il codice {code}")


def _bbox_args(options: Options) -> list[str]:
    return ["--bbox"] + [repr(value) for value in options.bbox]


def _worldcover_file(name: str) -> str:
    return f"ESA_WorldCover_10m_2021_v200_{name}_Map.tif"


def stage_dem(options: Options, report) -> None:
    if options.dem:
        files = options.dem_files()
        if not files:
            raise StageFailed(f"nessun file corrisponde a {options.dem}")
        report(f"  i tuoi DEM: {len(files)} file")
        return
    result = fetch_dem.fetch_copernicus(options.bbox, options.data_path("copernicus"), resolution=30, log=report)
    if result.get("failures"):
        raise StageFailed(f"{result['failures']} tile del DEM non scaricate: rilancia (riprende)")


def _remote_headers(url: str, timeout: float = 30.0) -> dict | None:
    """Le intestazioni che dicono se un file e' cambiato sul server; None se non si raggiunge."""
    try:
        request = urllib.request.Request(url, method="HEAD")
        with urllib.request.urlopen(request, timeout=timeout) as response:
            headers = response.headers
            return {"etag": headers.get("ETag") or "", "lastModified": headers.get("Last-Modified") or "",
                    "length": headers.get("Content-Length") or ""}
    except (urllib.error.URLError, OSError, ValueError):
        return None


def _same_version(first: dict, second: dict) -> bool:
    if first.get("etag") and second.get("etag"):
        return first["etag"] == second["etag"]
    return (first.get("lastModified"), first.get("length")) == (second.get("lastModified"), second.get("length"))


def _read_json(path: str) -> dict | None:
    try:
        with open(path, encoding="utf-8") as handle:
            return json.load(handle)
    except (OSError, ValueError):
        return None


def _write_json(path: str, document: dict) -> None:
    temporary = f"{path}.tmp"
    with open(temporary, "w", encoding="utf-8") as handle:
        json.dump(document, handle, indent=2)
    os.replace(temporary, path)


def refresh_download(url: str, path: str, *, update: bool, report: Callable[[str], None],
                     headers=_remote_headers, download=None) -> bool:
    """
    Scarica `url` in `path` se manca o se sul server e' cambiato. Ritorna True se ha scaricato.

    Accanto al file, <file>.info.json ricorda le intestazioni HTTP dello
    scaricamento (ETag, Last-Modified, lunghezza): alla volta dopo, se il
    server dice le stesse cose, il file e' quello. Un file senza (scaricato a
    mano, o da una versione vecchia) si confronta con la data del server.
    Senza rete si tiene quello che c'e'.
    """
    download = download or (lambda source, target: fetchosm.download(source, target, report=report))
    info_path = path + ".info.json"
    name = os.path.basename(path)
    remote = headers(url) if (update or not os.path.exists(path)) else None
    if os.path.exists(path):
        if not update:
            report(f"  {name}: presente (senza controllare gli aggiornamenti)")
            return False
        if remote is None:
            report(f"  {name}: presente; non riesco a chiedere al server se e' cambiato, tengo questo")
            return False
        local = _read_json(info_path)
        if local is not None and _same_version(local, remote):
            report(f"  {name}: aggiornato (uguale a quello sul server)")
            return False
        if local is None and remote.get("lastModified"):
            import email.utils
            try:
                server_time = email.utils.parsedate_to_datetime(remote["lastModified"]).timestamp()
            except (TypeError, ValueError):
                server_time = None
            if server_time is not None and server_time <= os.path.getmtime(path):
                _write_json(info_path, remote)
                report(f"  {name}: presente, non piu' vecchio di quello sul server")
                return False
        report(f"  {name}: sul server c'e' una versione nuova, la riscarico")
    else:
        report(f"  {name}: lo scarico")
    # La cartella prima di tutto: la prima volta (dati\mare) non c'e' ancora.
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    # Un pezzo scaricato di una versione diversa non si continua: si ricomincia.
    part_info = path + ".part.info.json"
    if os.path.exists(path + ".part"):
        started = _read_json(part_info)
        if remote is None or started is None or not _same_version(started, remote):
            os.remove(path + ".part")
    if remote is not None:
        _write_json(part_info, remote)
    download(url, path)
    if remote is not None:
        _write_json(info_path, remote)
    if os.path.exists(part_info):
        os.remove(part_info)
    return True


def stage_osm(options: Options, report) -> None:
    refresh_download(fetchosm.url_for(options.profile.osm_area), options.osm_file(), update=options.update,
                     report=report)


def stage_sea(options: Options, report) -> None:
    if not options.profile.sea:
        report("  l'area non tocca il mare: niente poligoni del mare")
        return
    refresh_download(fetchosm.WATER_POLYGONS_URL, options.sea_file(), update=options.update, report=report)


def stage_worldcover(options: Options, report) -> None:
    from . import vegbuild
    directory = options.data_path("worldcover")
    os.makedirs(directory, exist_ok=True)
    for name in options.worldcover_names():
        path = os.path.join(directory, _worldcover_file(name))
        if os.path.exists(path):
            report(f"  {name}: gia' presente")
            continue
        try:
            fetchosm.download(vegbuild.WORLDCOVER_URL.format(name=name), path, report=report)
            report(f"  {name}: scaricato")
        except urllib.error.HTTPError as error:
            if error.code in (403, 404):
                report(f"  {name}: non esiste (mare aperto)")
                continue
            raise
    if not glob.glob(os.path.join(directory, "*.tif")):
        raise StageFailed("nessun file WorldCover scaricato: controlla la rete")


def stage_imagery_fetch(options: Options, report) -> None:
    if options.imagery_input:
        report("  le tue ortofoto: niente da scaricare")
        return
    if os.path.exists(os.path.join(options.sentinel_dir(), fetchimagery.ORDER_FILENAME)):
        report(f"  le scene del {options.year} ci sono gia' (non cambiano): {options.sentinel_dir()}")
        return
    paths = fetchimagery.fetch(options.bbox, options.sentinel_dir(), year=options.year, months=list(options.months),
                               area=options.profile.imagery_area, report=report)
    if not paths:
        raise StageFailed("nessuna scena Sentinel-2 procurata")


def stage_terrain(options: Options, report) -> None:
    files = options.dem_files()
    if not files:
        raise StageFailed("nessun file del DEM per l'area: lo stadio 'dem' e' finito?")
    argv = ["build", "-i", *files, "-o", options.path("terreno"), *_bbox_args(options),
            "--name", f"{options.profile.name} terreno", "--jobs", str(options.jobs),
            "--source-description", "i tuoi DEM" if options.dem else "Copernicus DEM GLO-30 (ESA, Airbus, DLR)",
            "--vertical-crs", options.dem_vertical_crs]
    if options.terrain_max_level is not None:
        argv += ["--max-level", str(options.terrain_max_level)]
    _run_cli(argv, report)


def stage_imagery(options: Options, report) -> None:
    inputs = options.imagery_input or ["@" + os.path.join(options.sentinel_dir(), fetchimagery.ORDER_FILENAME)]
    description = "le tue ortofoto" if options.imagery_input else "Sentinel-2 L2A TCI, Copernicus, senza nuvole"
    _run_cli(["build-imagery", "-i", *inputs, "-o", options.path("ortofoto"), "--name", f"{options.profile.name} ortofoto",
              "--source-description", description], report)


def stage_roads(options: Options, report) -> None:
    _run_cli(["build-roads", "-i", options.osm_file(), "-o", options.path("strade"), *_bbox_args(options),
              "--name", f"{options.profile.name} strade", "--jobs", str(options.jobs)], report)


def stage_water(options: Options, report) -> None:
    argv = ["build-water", "--osm", options.osm_file(), "--terrain", options.path("terreno"),
            "-o", options.path("acqua"), *_bbox_args(options), "--name", f"{options.profile.name} acqua",
            "--jobs", str(options.jobs)]
    if options.profile.sea:
        argv += ["--sea", options.sea_file()]
    if options.bathymetry:
        argv += ["--bathymetry", options.bathymetry]
    _run_cli(argv, report)


def stage_vegetation(options: Options, report) -> None:
    _run_cli(["build-vegetation", "--terrain", options.path("terreno"), *_bbox_args(options),
              "--worldcover", options.data_path("worldcover"), "-o", options.path("vegetazione"),
              "--name", f"{options.profile.name} vegetazione"], report)


def stage_buildings(options: Options, report) -> None:
    _run_cli(["build-buildings", "--osm", options.osm_file(), "--terrain", options.path("terreno"),
              *_bbox_args(options), "-o", options.path("edifici"), "--name", f"{options.profile.name} edifici",
              "--jobs", str(options.jobs)], report)


def stage_materials(options: Options, report) -> None:
    argv = ["build-materials", "--terrain", options.path("terreno"), *_bbox_args(options),
            "--worldcover", options.data_path("worldcover"), "-o", options.path("materiali"),
            "--name", f"{options.profile.name} materiali", "--level", str(options.materials_level),
            "--jobs", str(options.jobs)]
    for layer, flag in (("acqua", "--water"), ("strade", "--roads"), ("edifici", "--buildings")):
        if options.wants(layer) and os.path.exists(os.path.join(options.path(layer), "manifest.json")):
            argv += [flag, options.path(layer)]
    _run_cli(argv, report)


VERIFY_COMMANDS = {"terreno": "verify", "ortofoto": "verify-imagery", "strade": "verify-roads",
                   "acqua": "verify-water", "vegetazione": "verify-vegetation", "edifici": "verify-buildings",
                   "materiali": "verify-materials"}


def stage_verify(options: Options, report) -> None:
    failed = []
    for layer in LAYERS:
        if layer != "terreno" and not options.wants(layer):
            continue
        report(f"  -- {layer}")
        try:
            _run_cli([VERIFY_COMMANDS[layer], "-o", options.path(layer)], report)
        except StageFailed:
            failed.append(layer)
    if failed:
        raise StageFailed(f"la verifica ha trovato problemi in: {', '.join(failed)}")


def _folder_mb(path: str) -> float:
    total = 0
    for directory, directories, files in os.walk(path):
        directories[:] = [name for name in directories if name != "_work"]
        total += sum(os.path.getsize(os.path.join(directory, name)) for name in files)
    return total / 1e6


ATTRIBUTIONS = {
    "terreno": "Copernicus DEM GLO-30: (c) DLR e.V. 2010-2014 e (c) Airbus Defence and Space GmbH 2014-2018, "
               "fornito nell'ambito del programma Copernicus dell'Unione Europea (ESA). Uso libero con attribuzione.",
    "ortofoto": "Contiene dati Copernicus Sentinel modificati (anno delle scene), ESA. Licenza libera e aperta.",
    "osm": "Dati (c) contributori di OpenStreetMap (https://www.openstreetmap.org/copyright), ODbL 1.0; "
           "estratti di Geofabrik; poligoni del mare di osmdata.openstreetmap.de.",
    "worldcover": "ESA WorldCover project 2021 / Contains modified Copernicus Sentinel data (2021) processed by "
                  "ESA WorldCover consortium. CC BY 4.0.",
}


def stage_manifest(options: Options, report) -> None:
    layers = {}
    for layer in LAYERS:
        root = options.path(layer)
        manifest_path = os.path.join(root, "manifest.json")
        if (layer == "terreno" or options.wants(layer)) and os.path.exists(manifest_path):
            with open(manifest_path, encoding="utf-8") as handle:
                kind = json.load(handle).get("datasetKind", "terrain")
            layers[layer] = {"path": layer, "kind": kind, "sizeMb": round(_folder_mb(root), 1)}
    if "terreno" not in layers:
        raise StageFailed("manca il terreno: il database non si puo' aprire")
    west, south, east, north = options.bbox
    document = {
        "formatVersion": DATABASE_FORMAT,
        "datasetKind": "database",
        "name": options.profile.name,
        "description": options.profile.description,
        "boundingBox": {"west": west, "south": south, "east": east, "north": north},
        "created": datetime.datetime.now().isoformat(timespec="seconds"),
        "layers": layers,
        "openOrder": [layer for layer in LAYERS if layer in layers],
        "sources": {
            "dem": "i tuoi DEM" if options.dem else "Copernicus DEM GLO-30",
            "osm": os.path.basename(options.osm_file()),
            "imagery": "le tue ortofoto" if options.imagery_input else f"Sentinel-2 L2A {options.year}, mesi {list(options.months)}",
            "landCover": "ESA WorldCover 10 m 2021 v200",
        },
    }
    temporary = options.path("database.json.tmp")
    with open(temporary, "w", encoding="utf-8") as handle:
        json.dump(document, handle, indent=2, ensure_ascii=False)
    os.replace(temporary, options.path("database.json"))

    with open(options.path("ATTRIBUZIONI.txt"), "w", encoding="utf-8") as handle:
        handle.write(f"Database GeoWorld '{options.profile.name}': da dove vengono i dati.\n\n")
        if not options.dem:
            handle.write("TERRENO\n" + ATTRIBUTIONS["terreno"] + "\n\n")
        if "ortofoto" in layers and not options.imagery_input:
            handle.write("ORTOFOTO\n" + ATTRIBUTIONS["ortofoto"] + "\n\n")
        handle.write("STRADE, ACQUA, EDIFICI\n" + ATTRIBUTIONS["osm"] + "\n\n")
        handle.write("VEGETAZIONE E MATERIALI\n" + ATTRIBUTIONS["worldcover"] + "\n")

    absolute = os.path.abspath(options.output)
    with open(options.path("LEGGIMI.txt"), "w", encoding="utf-8") as handle:
        handle.write(f"Database GeoWorld '{options.profile.name}': {options.profile.description}\n\n")
        handle.write("In Unreal (Play), nella console (tasto ~):\n\n")
        handle.write(f'    geo.Database.Open "{absolute}"\n\n')
        handle.write("apre tutti gli strati e porta la camera sopra l'area.\n\n")
        handle.write("Strati:\n")
        for layer, info in layers.items():
            handle.write(f"  {layer:<12} {info['sizeMb']:10,.1f} MB\n")
        handle.write("\nRifarlo, aggiornarlo o riprenderlo: lo stesso comando (vedi stato.json e log.txt).\n")
    report(f"  database.json: {len(layers)} strati, {sum(info['sizeMb'] for info in layers.values()):,.0f} MB")
    report("")
    report("In Unreal (Play), nella console:")
    report(f'  geo.Database.Open "{absolute}"')


STAGE_FUNCTIONS = {
    "dem": stage_dem, "osm": stage_osm, "mare": stage_sea, "worldcover": stage_worldcover,
    "immagini": stage_imagery_fetch, "terreno": stage_terrain, "ortofoto": stage_imagery,
    "strade": stage_roads, "acqua": stage_water, "vegetazione": stage_vegetation, "edifici": stage_buildings,
    "materiali": stage_materials, "verifica": stage_verify, "manifest": stage_manifest,
}

STAGE_DESCRIPTIONS = {
    "dem": "scarico il DEM", "osm": "scarico OpenStreetMap", "mare": "scarico i poligoni del mare",
    "worldcover": "scarico WorldCover", "immagini": "scarico Sentinel-2 e tolgo le nuvole",
    "terreno": "costruisco il terreno", "ortofoto": "costruisco le ortofoto", "strade": "costruisco le strade",
    "acqua": "costruisco l'acqua", "vegetazione": "costruisco la vegetazione", "edifici": "costruisco gli edifici",
    "materiali": "costruisco i materiali (sensori)", "verifica": "verifico tutti gli strati",
    "manifest": "scrivo database.json",
}


def stages_for(options: Options, phase: str = "tutto") -> list[str]:
    """Gli stadi della fase, tolti quelli degli strati saltati e quelli inutili."""
    stages = []
    for stage in PHASES[phase]:
        layer = STAGE_LAYER.get(stage)
        if layer and not options.wants(layer):
            continue
        if stage == "mare" and (not options.profile.sea or not options.wants("acqua")):
            continue
        if stage == "worldcover" and not (options.wants("vegetazione") or options.wants("materiali")):
            continue
        if stage == "osm" and not (options.wants("strade") or options.wants("acqua") or options.wants("edifici")):
            continue
        stages.append(stage)
    return stages


# =============================================================================
#  Che cosa entra in ogni strato (per sapere se e' cambiato)
# =============================================================================


def _files_stamp(paths: list[str], with_dates: bool = False) -> list:
    """
    Nome, dimensione e versione di ogni file: cambia se un file e' stato riscaricato.

    LA DATA NO, per i file scaricati: passando per una chiavetta (FAT32 tiene
    l'ora locale a 2 secondi, e l'ora legale la sposta di un'ora) cambierebbe
    senza che il file cambi, e si rifarebbe tutto. La versione e' quella del
    server, ricordata accanto al file (<file>.info.json: ETag, Last-Modified);
    per i file che non cambiano mai (DEM, WorldCover, scene) basta la
    dimensione. I file TUOI (--dem, --imagery-input) hanno anche la data
    (with_dates): li si sostituisce a mano, magari con uno della stessa misura.
    """
    stamp = []
    for path in sorted(paths):
        try:
            info = os.stat(path)
        except OSError:
            stamp.append([os.path.basename(path), None, None])
            continue
        record = _read_json(path + ".info.json") or {}
        version = record.get("etag") or record.get("lastModified") or ""
        stamp.append([os.path.basename(path), info.st_size, int(info.st_mtime) if with_dates else version])
    return stamp


def _sentinel_files(options: Options) -> list[str]:
    order = os.path.join(options.sentinel_dir(), fetchimagery.ORDER_FILENAME)
    files = [order]
    try:
        with open(order, encoding="utf-8") as handle:
            for line in handle:
                entry = line.strip()
                if entry and not entry.startswith("#") and not entry.startswith("/vsi"):
                    files.append(os.path.join(options.sentinel_dir(), entry))
    except OSError:
        pass
    return files


def stage_inputs(options: Options, stage: str, state: "State", *, legacy: bool = False) -> str:
    """
    L'impronta degli ingressi di uno strato: i file scaricati, le opzioni, gli strati sotto.
    legacy: com'era fino alla versione 1 (la data di tutti i file), per riconoscere le impronte vecchie.
    """
    def upstream(name: str) -> list:
        record = state.data["stages"].get(name, {})
        return [name, record.get("inputs"), record.get("generation")]

    def stamp(paths: list[str], own: bool = False) -> list:
        return _files_stamp(paths, with_dates=own or legacy)

    box = list(options.bbox)
    if stage == "terreno":
        parts = [box, stamp(options.dem_files(), own=bool(options.dem)), options.dem_vertical_crs,
                 options.terrain_max_level]
    elif stage == "ortofoto":
        if options.imagery_input:
            files = []
            for pattern in options.imagery_input:
                files.extend(glob.glob(pattern.lstrip("@"), recursive=True))
            parts = [box, stamp(files, own=True)]
        else:
            parts = [box, stamp(_sentinel_files(options))]
    elif stage == "strade":
        parts = [box, stamp([options.osm_file()])]
    elif stage == "acqua":
        sea = [options.sea_file()] if options.profile.sea else []
        extra = [options.bathymetry] if options.bathymetry else []
        parts = [box, stamp([options.osm_file()] + sea + extra), upstream("terreno")]
    elif stage == "vegetazione":
        parts = [box, stamp(glob.glob(options.data_path("worldcover", "*.tif"))), upstream("terreno")]
    elif stage == "edifici":
        parts = [box, stamp([options.osm_file()]), upstream("terreno")]
    elif stage == "materiali":
        layers = [upstream(name) for name in ("terreno", "acqua", "strade", "edifici") if name == "terreno" or options.wants(name)]
        parts = [box, stamp(glob.glob(options.data_path("worldcover", "*.tif"))), layers, options.materials_level]
    else:
        return ""
    return json.dumps(parts, sort_keys=True)


#: La versione delle impronte in stato.json. 2: i file scaricati senza la data (la chiavetta la cambia).
FINGERPRINT_VERSION = 2


def migrate_fingerprints(options: Options, state: "State", report: Callable[[str], None]) -> int:
    """
    Le impronte di uno stato.json scritto prima della versione 2 avevano la data
    dei file scaricati. Senza questo, il cambio farebbe ricostruire tutto una
    volta. Per ogni strato: se l'impronta vecchia, ricalcolata adesso, e' quella
    scritta (i file sono ancora quelli), si scrive quella nuova; se no si lascia
    (i file sono cambiati davvero: lo strato si rifara').
    Nell'ordine degli stadi, perche' un'impronta contiene quelle degli strati sotto:
    la vecchia si ricalcola con i loro valori vecchi, la nuova con quelli gia' nuovi.
    Ritorna quanti strati ha aggiornato.
    """
    if int(state.data.get("fingerprintVersion", 1)) >= FINGERPRINT_VERSION:
        return 0
    old = State.__new__(State)
    old.data = json.loads(json.dumps(state.data))
    updated = 0
    for stage in BUILD_STAGES:
        record = state.data["stages"].get(stage)
        if not record or not record.get("inputs"):
            continue
        if stage_inputs(options, stage, old, legacy=True) == record["inputs"]:
            record["inputs"] = stage_inputs(options, stage, state)
            updated += 1
    state.data["fingerprintVersion"] = FINGERPRINT_VERSION
    state.save()
    if updated:
        report(f"  stato.json: {updated} impronte aggiornate al formato nuovo (senza le date), niente da rifare")
    return updated


def missing_inputs(options: Options, stage: str) -> str | None:
    """Che cosa manca per costruire uno strato (lo scarica la fase 'scarica'); None se c'e' tutto."""
    if stage == "terreno" and not options.dem_files():
        return "il DEM"
    if stage in ("strade", "acqua", "edifici") and not os.path.exists(options.osm_file()):
        return f"l'estratto OpenStreetMap ({os.path.basename(options.osm_file())})"
    if stage == "acqua" and options.profile.sea and not os.path.exists(options.sea_file()):
        return "i poligoni del mare"
    if stage in ("vegetazione", "materiali") and not glob.glob(options.data_path("worldcover", "*.tif")):
        return "WorldCover"
    if stage == "ortofoto" and not options.imagery_input and \
            not os.path.exists(os.path.join(options.sentinel_dir(), fetchimagery.ORDER_FILENAME)):
        return f"le scene Sentinel-2 del {options.year}"
    return None


# =============================================================================
#  Lo stato e il registro
# =============================================================================


class State:
    def __init__(self, path: str):
        self.path = path
        try:
            with open(path, encoding="utf-8") as handle:
                self.data = json.load(handle)
        except (FileNotFoundError, ValueError):
            self.data = {"fingerprintVersion": FINGERPRINT_VERSION}   # nuovo: gia' nel formato di adesso
        self.data.setdefault("stages", {})

    def save(self) -> None:
        os.makedirs(os.path.dirname(self.path) or ".", exist_ok=True)
        temporary = f"{self.path}.tmp"
        with open(temporary, "w", encoding="utf-8") as handle:
            json.dump(self.data, handle, indent=2, ensure_ascii=False)
        os.replace(temporary, self.path)

    def done(self, stage: str) -> bool:
        return bool(self.data["stages"].get(stage, {}).get("done"))

    def inputs(self, stage: str) -> str | None:
        return self.data["stages"].get(stage, {}).get("inputs")

    def start(self, stage: str, inputs: str) -> None:
        """Si comincia (o si riprende) uno strato con questi ingressi."""
        self.data["stages"][stage] = {"done": False, "inputs": inputs}
        self.save()

    def mark(self, stage: str, seconds: float) -> None:
        # La generazione cresce a ogni strato finito: chi si appoggia su questo strato
        # vede che e' stato rifatto (anche due volte nello stesso secondo).
        self.data["generation"] = int(self.data.get("generation", 0)) + 1
        record = self.data["stages"].setdefault(stage, {})
        record.update({"done": True, "seconds": round(seconds, 1), "generation": self.data["generation"],
                       "when": datetime.datetime.now().isoformat(timespec="seconds")})
        self.save()

    def forget(self, stage: str) -> None:
        self.data["stages"].pop(stage, None)


class _Tee:
    """Scrive su due flussi (lo schermo e log.txt)."""

    def __init__(self, first, second):
        self.first, self.second = first, second

    def write(self, text):
        self.first.write(text)
        self.second.write(text)
        return len(text)

    def flush(self):
        self.first.flush()
        self.second.flush()


# =============================================================================
#  Il comando
# =============================================================================


# =============================================================================
#  Le dipendenze fra gli stadi, e chi li esegue
# =============================================================================

#: Chi aspetta chi (fra gli stadi della stessa esecuzione: quelli che non ci
#: sono, perche' di un'altra fase o saltati, non si aspettano).
STAGE_DEPENDS = {
    "terreno": ("dem",),
    "ortofoto": ("immagini",),
    "strade": ("osm",),
    "acqua": ("terreno", "osm", "mare"),
    "vegetazione": ("terreno", "worldcover"),
    "edifici": ("terreno", "osm"),
    "materiali": ("terreno", "acqua", "strade", "edifici", "worldcover"),
    "verifica": LAYERS,
    "manifest": LAYERS + ("verifica",),
}

RUN_PY = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "run.py")


def options_to_json(options: Options) -> str:
    import dataclasses
    return json.dumps(dataclasses.asdict(options), ensure_ascii=False)


def options_from_json(text: str) -> Options:
    document = json.loads(text)
    profile = document.pop("profile")
    profile["bbox"] = tuple(profile["bbox"])
    document["skip"] = tuple(document.get("skip") or ())
    document["months"] = tuple(document.get("months") or ())
    return Options(profile=Profile(**profile), **document)


def run_single_stage(options: Options, stage: str) -> int:
    """Uno stadio solo, in un processo suo (lo lancia lo scheduler): 0 se e' andato."""
    def say(message: str) -> None:
        print(message, file=sys.stderr, flush=True)

    try:
        STAGE_FUNCTIONS[stage](options, say)
    except (StageFailed, RuntimeError, OSError, ValueError, urllib.error.URLError) as error:
        say(f"ERRORE nello stadio '{stage}': {error}")
        return 1
    return 0


class _InlineStage:
    """Uno stadio eseguito qui, subito (una alla volta: --parallel 1)."""

    def __init__(self, stage: str, options: Options, report: Callable[[str], None]):
        self.log_path = None
        try:
            STAGE_FUNCTIONS[stage](options, report)
            self.returncode = 0
        except (StageFailed, RuntimeError, OSError, ValueError, urllib.error.URLError) as error:
            report(f"ERRORE nello stadio '{stage}': {error}")
            self.returncode = 1

    def poll(self):
        return self.returncode


class _ProcessStage:
    """Uno stadio in un processo suo: l'uscita in log_<stadio>.txt nella cartella del database."""

    def __init__(self, stage: str, options: Options, report: Callable[[str], None]):
        import subprocess
        folder = options.path("_stadi")
        os.makedirs(folder, exist_ok=True)
        options_path = os.path.join(folder, f"{stage}.json")
        with open(options_path, "w", encoding="utf-8") as handle:
            handle.write(options_to_json(options))
        self.log_path = options.path(f"log_{stage}.txt")
        self._log = open(self.log_path, "ab")
        self._log.write(f"\n=== {datetime.datetime.now().isoformat(timespec='seconds')} ===\n".encode("utf-8"))
        self._log.flush()
        environment = dict(os.environ, PYTHONIOENCODING="utf-8", PYTHONUNBUFFERED="1")
        self._process = subprocess.Popen(
            [sys.executable, RUN_PY, "database", "--run-stage", stage, "--options-file", options_path],
            stdout=self._log, stderr=subprocess.STDOUT, env=environment)
        self.returncode = None

    def poll(self):
        code = self._process.poll()
        if code is not None and self.returncode is None:
            self.returncode = code
            self._log.close()
        return code


def _last_lines(path: str | None, count: int) -> list[str]:
    if not path:
        return []
    try:
        with open(path, "r", encoding="utf-8", errors="replace") as handle:
            lines = [line.rstrip() for line in handle if line.strip()]
    except OSError:
        return []
    return lines[-count:]


def prepare_stage(options: Options, stage: str, state: "State", redo: tuple, report) -> str:
    """
    Prima di uno stadio di costruzione: "run" (da fare, o da riprendere), "skip"
    (gia' fatto con gli stessi ingressi) o "missing" (mancano i dati scaricati).
    Se gli ingressi sono cambiati (o --redo) la cartella dello strato si cancella.
    """
    if stage not in BUILD_STAGES or stage in ("verifica", "manifest"):
        return "run"
    missing = missing_inputs(options, stage)
    if missing:
        report(f"  {stage}: manca {missing}")
        return "missing"
    inputs = stage_inputs(options, stage, state)
    previous = state.inputs(stage)
    if state.done(stage) and previous == inputs and stage not in redo:
        report(f"  {stage}: gia' fatto, i suoi ingressi non sono cambiati")
        return "skip"
    if (previous is not None and previous != inputs) or stage in redo:
        # Ingressi diversi (o --redo): lo strato si rifa' da capo. Solo la cartella dello strato,
        # che e' nostra (la scrive il comando di questo stadio).
        folder = options.path(stage)
        reason = "rifatto a richiesta (--redo)" if stage in redo else "i suoi ingressi sono cambiati"
        if os.path.isdir(folder):
            report(f"  {stage}: {reason}: rifaccio lo strato da capo")
            shutil.rmtree(folder)
    elif previous == inputs:
        report(f"  {stage}: riprendo da dove era")
    state.start(stage, inputs)
    return "run"


def run(options: Options, *, phase: str = "tutto", dry_run: bool = False, redo: tuple = (), only: tuple = (),
        ignore_space: bool = False, online_plan: bool = True, parallel: int = 1, launcher=None,
        status_seconds: float = 60.0, poll_seconds: float = 0.5, report: Callable[[str], None] | None = None) -> int:
    """
    Esegue gli stadi della fase. Con parallel > 1 fino a tanti stadi insieme,
    quelli che non si aspettano (le ortofoto e le strade non aspettano il
    terreno; acqua, vegetazione ed edifici aspettano solo lui), ognuno in un
    processo suo con il suo registro (log_<stadio>.txt); i processori (jobs) si
    dividono fra quelli che partono insieme. Se uno stadio fallisce si va avanti
    con quelli che non dipendono da lui.
    """
    def say(message: str) -> None:
        print(message, file=sys.stderr, flush=True)

    report = report or say
    plan = make_plan(options, online=online_plan)
    report_plan(options, plan, report)
    report("")
    if dry_run:
        report("Solo il piano (--dry-run): niente scaricato, niente costruito.")
        return 0
    if not check_space(options, plan, report, phase) and not ignore_space:
        report("ERRORE: spazio insufficiente (o stimato tale). Libera spazio, scegli un'altra cartella, "
               "o rilancia con --ignore-space.")
        return 3

    state = State(options.path("stato.json"))
    stored = state.data.get("fingerprint")
    if stored and stored != options.fingerprint():
        report("ERRORE: questa cartella contiene un database diverso (area, profilo o sorgenti).")
        report(f"  nella cartella : {stored}")
        report(f"  richiesto      : {options.fingerprint()}")
        report("  Usa un'altra cartella (-o), o cancella questa.")
        return 2
    state.data["fingerprint"] = options.fingerprint()
    state.save()
    migrate_fingerprints(options, state, report)

    stages = stages_for(options, phase)
    if only:
        stages = [stage for stage in stages if stage in only]
    parallel = max(1, int(parallel))
    if launcher is None:
        launcher = _InlineStage if parallel == 1 else _ProcessStage
    log_handle = open(options.path("log.txt"), "a", encoding="utf-8")
    original_stderr = sys.stderr
    sys.stderr = _Tee(original_stderr, log_handle)
    started = time.time()
    try:
        report(f"=== {datetime.datetime.now().isoformat(timespec='seconds')}: fase '{phase}', {len(stages)} stadi"
               + (f", fino a {parallel} insieme" if parallel > 1 else "") + " ===")
        outcome = _schedule(options, stages, state, redo, parallel, launcher, status_seconds, poll_seconds, report)
        minutes = (time.time() - started) / 60.0
        if outcome["missing"]:
            report("ERRORE: i dati di partenza non ci sono tutti. Lancia prima la fase 'scarica' "
                   "(scarica-database.bat, o geoworld database ... --phase scarica).")
            return 1
        if outcome["failed"]:
            report(f"\nNon andati: {', '.join(outcome['failed'])}"
                   + (f"; non fatti perche' dipendono da loro: {', '.join(outcome['blocked'])}" if outcome["blocked"] else ""))
            report("Rilancia lo stesso comando: rifa' solo quello che manca (e riprende gli strati interrotti).")
            return 1
        if phase == "scarica":
            report(f"\nDati pronti in {minutes:.0f} minuti: {os.path.abspath(options.data)}")
            report(f"Adesso: costruisci-database.bat {options.profile.name}  (o geoworld database {options.profile.name} "
                   "--phase costruisci)")
        else:
            rebuilt = outcome["ran"]
            report(f"\nDatabase pronto in {minutes:.0f} minuti: {os.path.abspath(options.output)}"
                   + (f" (fatti adesso: {', '.join(rebuilt)})" if rebuilt else ""))
        return 0
    finally:
        sys.stderr = original_stderr
        log_handle.close()


def _schedule(options: Options, stages: list[str], state: "State", redo: tuple, parallel: int, launcher,
              status_seconds: float, poll_seconds: float, report) -> dict:
    planned = set(stages)
    pending = list(stages)
    finished: set = set()          # fatti o saltati
    failed: list = []
    blocked: list = []
    ran: list = []
    missing = False
    running: dict = {}             # stadio -> (esecuzione, inizio)
    total_jobs = max(1, options.jobs)
    last_status = time.time()

    def depends(stage: str) -> list[str]:
        return [name for name in STAGE_DEPENDS.get(stage, ()) if name in planned]

    while pending or running:
        # --- chi e' pronto parte (nell'ordine degli stadi)
        if not missing:
            # Chi dipende da uno stadio fallito non si fa.
            for stage in list(pending):
                if any(name in failed or name in blocked for name in depends(stage)):
                    pending.remove(stage)
                    blocked.append(stage)
            ready = [stage for stage in pending if all(name in finished for name in depends(stage))]
            free = parallel - len(running)
            if ready and free > 0:
                launching = ready[:free]
                share = max(1, total_jobs // (len(running) + len(launching)))
                for stage in launching:
                    pending.remove(stage)
                    decision = prepare_stage(options, stage, state, redo, report)
                    if decision == "skip":
                        finished.add(stage)
                        continue
                    if decision == "missing":
                        missing = True
                        break
                    import dataclasses
                    stage_options = dataclasses.replace(options, jobs=share) if parallel > 1 else options
                    report(f"\n>> {stage}: {STAGE_DESCRIPTIONS[stage]}"
                           + (f"  ({share} processori, registro: log_{stage}.txt)" if parallel > 1 else ""))
                    running[stage] = (launcher(stage, stage_options, report), time.time())
                if missing:
                    pending.clear()
                continue          # si guarda subito se qualcuno ha finito (in linea: gia' fatto)

        # --- chi ha finito
        progressed = False
        for stage, (execution, stage_started) in list(running.items()):
            code = execution.poll()
            if code is None:
                continue
            progressed = True
            del running[stage]
            seconds = time.time() - stage_started
            if code == 0:
                state.mark(stage, seconds)
                finished.add(stage)
                ran.append(stage)
                report(f"<< {stage}: fatto in {seconds / 60.0:.1f} minuti")
            else:
                failed.append(stage)
                report(f"<< {stage}: NON ANDATO (codice {code})")
                for line in _last_lines(getattr(execution, "log_path", None), 15):
                    report(f"     | {line}")
                if getattr(execution, "log_path", None):
                    report(f"     (tutto in {execution.log_path})")
        if not progressed and running:
            if time.time() - last_status >= status_seconds:
                last_status = time.time()
                parts = []
                for stage, (execution, stage_started) in running.items():
                    tail = _last_lines(getattr(execution, "log_path", None), 1)
                    parts.append(f"{stage} {(time.time() - stage_started) / 60.0:.0f} min"
                                 + (f": {tail[0].strip()[:90]}" if tail else ""))
                report(f"   ... in corso: " + " | ".join(parts))
            time.sleep(poll_seconds)
    return {"failed": failed, "blocked": blocked, "ran": ran, "missing": missing}
