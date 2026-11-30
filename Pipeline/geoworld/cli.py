#!/usr/bin/env python3
"""
Orchestrazione della pipeline: da GeoTIFF TINITALY a piramide di tile GeoWorld.

Gli stadi sono sei e si eseguono in ordine. Ognuno e' saltato se il suo stato
registrato dice che e' gia' stato fatto con gli stessi input e parametri, quindi
rilanciare il comando dopo un'interruzione riprende da dove era rimasto.

    1. inventory   scansiona i sorgenti e costruisce il mosaico virtuale (VRT)
    2. geoid       verifica la griglia geoidica e calcola N sull'area
    3. warp        riproietta in EPSG:4326 sulla griglia dei post del livello
                   piu' fine e converte le quote in ellissoidiche
    4. pyramid     riduce di livello in livello fino al livello minimo
    5. tiles       ritaglia le tile di ogni livello
    6. manifest    scrive manifest.json e gli indici per livello
"""

from __future__ import annotations

import argparse
import glob
import json
import math
import os
import sys
import time

# NOTA: numpy NON si importa qui in cima, e nemmeno Pillow.
#
# Un import in testa a cli.py e' un import che avviene per OGNI comando,
# check-env compreso. Ma check-env esiste proprio per dire cosa manca
# nell'ambiente: se muore importando cio' che deve diagnosticare, l'utente
# riceve una traceback invece della risposta. Le due librerie si importano
# dentro le funzioni che le usano davvero.

from . import __version__, tiling, tileformat, geoid, environment, fetch as fetch_module, manifest as manifest_module
from . import starbuild
from . import cigi
from . import dis
from . import entitygen
from . import modelconvert
from . import (fetchimagery, imagecut, imageformat, imagerybuild,
               imagerymanifest)
# Fase 8: le linee (strade, ferrovie, piste). Moduli che importano GDAL e
# numpy solo dentro le funzioni, come gli altri.
from . import fetchosm, roadclasses, vectorbuild, vectorformat
from . import waterbuild, waterclasses, waterformat
from . import vegbuild, vegclasses, vegformat
from . import bldbuild, bldclasses, bldformat
from . import matbuild, matclasses, matformat
from . import dbbuild
from . import portable
from .raster import (LevelGrid, level_grid_for_bbox, build_source_vrt, source_bounds_wgs84,
                     source_ground_resolution, check_level_is_feasible,
                     warp_and_convert_heights, reduce_level,
                     write_undulation_geotiff, read_undulation_geotiff)
from .tilecut import cut_level
from .state import PipelineState

STAGES = ["inventory", "geoid", "warp", "pyramid", "tiles", "manifest"]


# --- utilita' di stampa ----------------------------------------------------

def log(message: str) -> None:
    print(message, file=sys.stderr, flush=True)


def stage_header(index: int, name: str, skipped: bool = False) -> None:
    marker = "  (gia' fatto, salto)" if skipped else ""
    log(f"\n[{index}/{len(STAGES)}] {name}{marker}")


def make_progress(label: str):
    state = {"last": -1.0, "start": time.time()}

    def progress(done: int, total: int) -> None:
        fraction = done / max(total, 1)
        if fraction - state["last"] < 0.05 and done < total:
            return
        state["last"] = fraction
        elapsed = time.time() - state["start"]
        log(f"      {label}: {fraction * 100:5.1f}%  ({done}/{total}, {elapsed:.0f}s)")

    return progress


def human_bytes(count: float) -> str:
    for unit in ("B", "kB", "MB", "GB", "TB"):
        if count < 1024 or unit == "TB":
            return f"{count:.1f} {unit}"
        count /= 1024
    return f"{count:.1f} TB"


# --- comando principale ----------------------------------------------------

def expand_source_patterns(patterns: list[str]) -> list[str]:
    """
    I file sorgente del terreno, dai pattern della riga di comando: ordinati e
    senza doppioni. "**" scende in tutte le sottocartelle: i DTED stanno
    spesso in una cartella per longitudine (dted/E016/N38.dt2), e con
    "dted/**/*.dt2" si prendono tutti, a qualunque profondita'.
    """
    return sorted({path for pattern in patterns for path in glob.glob(pattern, recursive=True)})


def command_build(args: argparse.Namespace) -> int:
    # Fallire subito e con un messaggio utile, invece di un ImportError nudo
    # dopo che l'utente ha gia' lanciato un'elaborazione da ore.
    try:
        from osgeo import gdal  # noqa: F401
        import pyproj           # noqa: F401
    except ImportError as error:
        log(f"Dipendenza mancante: {error}")
        log("Lancia 'python run.py check-env' per la diagnosi e le istruzioni.")
        return 4

    inputs = expand_source_patterns(args.input)
    if not inputs:
        log(f"Nessun file corrisponde a {args.input}")
        return 2

    work_dir = args.work or os.path.join(args.output, "_work")
    os.makedirs(args.output, exist_ok=True)
    os.makedirs(work_dir, exist_ok=True)

    state = PipelineState(os.path.join(work_dir, "state.json"))
    for stage in args.redo:
        state.invalidate(stage)

    vrt_path = os.path.join(work_dir, "source.vrt")
    undulation_path = os.path.join(work_dir, "geoid_undulation.tif")

    # ---------------------------------------------------------------- 1 ----
    fingerprint = PipelineState.fingerprint({"stage": "inventory"}, inputs)
    if state.is_complete("inventory", fingerprint):
        stage_header(1, "inventory", skipped=True)
        source_info = state.info("inventory")
    else:
        stage_header(1, "inventory")
        log(f"      {len(inputs)} file sorgente")
        source_info = build_source_vrt(inputs, vrt_path, source_crs=args.source_crs)
        source_info["boundsWgs84"] = source_bounds_wgs84(vrt_path)
        source_info["resolution"] = source_ground_resolution(vrt_path)
        source_info["files"] = [os.path.basename(path) for path in inputs[:20]]
        state.mark_complete("inventory", fingerprint, [vrt_path], source_info)

    west, south, east, north = source_info["boundsWgs84"]
    if args.bbox:
        # Solo l'area chiesta: le tile del Copernicus sono quadrati di un grado,
        # e un'area di 30 km non deve costruirne novemila km2.
        clip_west, clip_south, clip_east, clip_north = args.bbox
        west, south = max(west, clip_west), max(south, clip_south)
        east, north = min(east, clip_east), min(north, clip_north)
        if west >= east or south >= north:
            log(f"      --bbox {args.bbox} non tocca i sorgenti "
                f"({source_info['boundsWgs84']})")
            return 2
    centre_latitude = (south + north) / 2.0

    # ------------------------------------------------------------------
    #  La risoluzione va misurata SUL TERRENO, non letta dal geotransform.
    #  Il geotransform e' nelle unita' del CRS sorgente: metri per TINITALY
    #  (UTM 32N), GRADI per il Copernicus DEM (EPSG:4326). Confondere le due
    #  cose fa scegliere un livello di piramide centomila volte troppo fine.
    # ------------------------------------------------------------------
    resolution = source_info["resolution"]
    source_resolution = resolution["finestMetres"]

    log(f"      mosaico  : {source_info['width']} x {source_info['height']} px, "
        f"{source_info['dataType']}, nodata={source_info['nodata']}")
    log(f"      formato  : {source_info.get('driver', '?')}")

    # AAIGrid e' il driver dei grid ESRI ASCII. Sono file di TESTO: occupano
    # circa dieci volte un GeoTIFF equivalente e si leggono molto piu' lentamente,
    # perche' ogni valore va convertito da stringa. Su TINITALY intero la
    # differenza e' fra minuti e ore.
    if source_info.get("driver") == "AAIGrid":
        log("      NOTA: i sorgenti sono grid ESRI ASCII (file di testo). La pipeline")
        log("            li legge, ma convertirli in GeoTIFF prima e' molto piu' veloce:")
        log('            gdal_translate -of GTiff -co COMPRESS=DEFLATE -co PREDICTOR=3 in.asc out.tif')
    log(f"      bbox     : {west:.5f} {south:.5f} {east:.5f} {north:.5f}")
    log(f"      pixel    : {resolution['nativePixelX']:.8g} {resolution['nativeUnits']} "
        f"(unita' del CRS sorgente)")
    log(f"      risoluzione sul terreno: {resolution['groundResolutionXMetres']:.2f} m "
        f"(lon) x {resolution['groundResolutionYMetres']:.2f} m (lat)")

    native_level = tiling.recommended_max_level(source_resolution, centre_latitude)
    max_level = args.max_level if args.max_level is not None else native_level
    min_level = args.min_level

    if min_level > max_level:
        log(f"      --min-level {min_level} e' maggiore di --max-level {max_level}.")
        return 2

    spacing_lon, spacing_lat = tiling.post_spacing_metres(max_level, centre_latitude)
    log(f"      livello nativo consigliato: {native_level}"
        f"   -> uso livelli {min_level}..{max_level}")
    log(f"      passo post al livello {max_level}: "
        f"{spacing_lat:.2f} m in latitudine, {spacing_lon:.2f} m in longitudine")

    if native_level >= tiling.MAX_SUPPORTED_LEVEL:
        log("")
        log(f"      ATTENZIONE: il livello consigliato ha toccato il tetto "
            f"({tiling.MAX_SUPPORTED_LEVEL}).")
        log(f"      Significa che la risoluzione misurata ({source_resolution:.4g} m) e'")
        log("      implausibilmente fine. Controlla il CRS dei file sorgente, oppure")
        log("      imponi il livello a mano con --max-level.")
    elif max_level < native_level:
        log(f"      NOTA: al livello {max_level} si perde risoluzione rispetto al "
            f"dato sorgente (nativo: livello {native_level}).")

    # ---------------------------------------------------------------- 2 ----
    geoid_parameters = {"stage": "geoid", "verticalCrs": args.vertical_crs,
                        "spacing": args.geoid_spacing, "maxError": args.max_geoid_error,
                        "bbox": [west, south, east, north]}
    fingerprint = PipelineState.fingerprint(geoid_parameters)
    if state.is_complete("geoid", fingerprint):
        stage_header(2, "geoid", skipped=True)
        geoid_info = state.info("geoid")
    else:
        stage_header(2, "geoid")
        log(f"      verifica della trasformazione verticale verso {args.vertical_crs}...")
        transform_info = geoid.check_vertical_transform(args.vertical_crs)
        log(f"      pipeline PROJ: {transform_info.description}")
        for name, _, _, undulation in transform_info.sample_points:
            log(f"        N({name}) = {undulation:.3f} m")

        undulation_grid, undulation_geotransform, error, used_spacing = \
            geoid.build_aligned_undulation_grid(
                (west, south, east, north), args.vertical_crs,
                max_error_m=args.max_geoid_error,
                spacing_deg=args.geoid_spacing, log=log)

        write_undulation_geotiff(undulation_path, undulation_grid, undulation_geotransform)

        if error["maxErrorM"] > args.max_geoid_error:
            log("")
            log(f"      ERRORE: dopo il raffinamento l'errore resta "
                f"{error['maxErrorM'] * 1000:.3f} mm, sopra la soglia di "
                f"{args.max_geoid_error * 1000:.1f} mm.")
            log("      Se il datum verticale non e' EGM2008 o EGM96, il passo nativo")
            log("      della sua griglia non e' noto e l'allineamento non e' automatico:")
            log("      prova --geoid-spacing con un sottomultiplo del passo di quella griglia,")
            log(f"      oppure alza la soglia con --max-geoid-error.")
            return 3

        geoid_info = {"transform": transform_info.as_dict(), "interpolationError": error,
                      "samplingSpacingDeg": used_spacing}
        state.mark_complete("geoid", fingerprint, [undulation_path], geoid_info)

    undulation_grid, undulation_geotransform = read_undulation_geotiff(undulation_path)

    # ---------------------------------------------------------------- 3 ----
    grids = {level: level_grid_for_bbox(level, (west, south, east, north))
             for level in range(min_level, max_level + 1)}

    # Riepilogo PRIMA di muovere un byte: dimensione di ogni raster intermedio e
    # numero di tile candidate. E' qui che un livello massimo sbagliato si vede
    # a colpo d'occhio, invece di manifestarsi come un errore di GDAL dopo
    # minuti di elaborazione.
    log("")
    log("      livello      raster (post)        intermedio    tile candidate")
    total_intermediate = 0
    total_candidates = 0
    for level in range(max_level, min_level - 1, -1):
        grid = grids[level]
        intermediate = grid.width * grid.height * 4
        total_intermediate += intermediate
        x0, y0, x1, y1 = tiling.tile_range_for_bbox(level, west, south, east, north)
        candidates = (x1 - x0 + 1) * (y1 - y0 + 1)
        total_candidates += candidates
        log(f"      {level:>7}   {grid.width:>8,} x {grid.height:<8,}  "
            f"{human_bytes(intermediate):>10}    {candidates:>12,}")
    log(f"      totale intermedi ~{human_bytes(total_intermediate)} "
        f"(compressi: molto meno), fino a {total_candidates:,} tile "
        f"= {human_bytes(total_candidates * tileformat.TILE_BYTES)}")
    log("")

    try:
        check_level_is_feasible(grids[max_level])
    except RuntimeError as error:
        log(str(error))
        return 5

    def level_raster(level: int) -> str:
        return os.path.join(work_dir, f"height_L{level:02d}.tif")

    warp_parameters = {"stage": "warp", "level": max_level, "resampling": args.resampling,
                       "bbox": [west, south, east, north], "verticalCrs": args.vertical_crs,
                       "geoidSpacing": geoid_info.get("samplingSpacingDeg")}
    fingerprint = PipelineState.fingerprint(warp_parameters, [vrt_path, undulation_path])
    if state.is_complete("warp", fingerprint):
        stage_header(3, "warp", skipped=True)
        warp_info = state.info("warp")
    else:
        stage_header(3, "warp")
        grid = grids[max_level]
        log(f"      raster livello {max_level}: {grid.width} x {grid.height} post "
            f"({human_bytes(grid.width * grid.height * 4)} non compressi)")
        log(f"      riproiezione orizzontale EPSG:4326, ricampionamento '{args.resampling}'")
        log(f"      quote ortometriche -> ellissoidiche (+N)")

        warp_info = warp_and_convert_heights(
            vrt_path, grid, level_raster(max_level), undulation_grid,
            undulation_geotransform, args.resampling, source_info["nodata"],
            progress=make_progress("warp"))

        coverage = warp_info["validPosts"] / max(warp_info["totalPosts"], 1)
        log(f"      post con dato: {warp_info['validPosts']:,} su "
            f"{warp_info['totalPosts']:,} ({coverage * 100:.1f}% del bbox)")
        log(f"      quote ellissoidiche: {warp_info['minHeightM']:.1f} .. "
            f"{warp_info['maxHeightM']:.1f} m")
        state.mark_complete("warp", fingerprint, [level_raster(max_level)], warp_info)

    # ---------------------------------------------------------------- 4 ----
    pyramid_parameters = {"stage": "pyramid", "minLevel": min_level, "maxLevel": max_level}
    fingerprint = PipelineState.fingerprint(pyramid_parameters, [level_raster(max_level)])
    if state.is_complete("pyramid", fingerprint):
        stage_header(4, "pyramid", skipped=True)
    else:
        stage_header(4, "pyramid")
        for level in range(max_level - 1, min_level - 1, -1):
            log(f"      livello {level}: {grids[level].width} x {grids[level].height} post")
            reduce_level(level_raster(level + 1), grids[level + 1],
                         level_raster(level), grids[level])
        state.mark_complete("pyramid", fingerprint,
                            [level_raster(level) for level in range(min_level, max_level)])

    # ---------------------------------------------------------------- 5 ----
    tiles_parameters = {"stage": "tiles", "minLevel": min_level, "maxLevel": max_level,
                        "tilePosts": tiling.TILE_POSTS,
                        "formatVersion": tileformat.FORMAT_VERSION}
    fingerprint = PipelineState.fingerprint(
        tiles_parameters, [level_raster(level) for level in range(min_level, max_level + 1)])

    level_summaries: list[manifest_module.LevelSummary] = []
    index_paths: list[str] = []

    if state.is_complete("tiles", fingerprint) and not args.force_tiles:
        stage_header(5, "tiles", skipped=True)
        level_summaries = [manifest_module.LevelSummary(**entry)
                           for entry in state.info("tiles").get("levels", [])]
        index_paths = [os.path.join(args.output, str(summary.level),
                                    manifest_module.INDEX_FILENAME)
                       for summary in level_summaries]
    else:
        stage_header(5, "tiles")
        total_written = 0
        for level in range(min_level, max_level + 1):
            tile_range = tiling.tile_range_for_bbox(level, west, south, east, north)
            x0, y0, x1, y1 = tile_range
            candidates = (x1 - x0 + 1) * (y1 - y0 + 1)
            log(f"      livello {level:2d}: {candidates:,} tile candidate "
                f"(x {x0}..{x1}, y {y0}..{y1})")

            entries, written = cut_level(
                level_raster(level), grids[level], level, args.output, tile_range,
                undulation_grid, undulation_geotransform,
                jobs=args.jobs, force=args.force_tiles,
                progress=make_progress(f"livello {level}") if candidates > 4096 else None)

            total_written += written
            index_paths.append(manifest_module.write_level_index(args.output, level, entries))

            spacing_lon, spacing_lat = tiling.post_spacing_metres(level, centre_latitude)
            level_summaries.append(manifest_module.LevelSummary(
                level=level,
                tile_count=len(entries),
                tile_x_min=min((e.x for e in entries), default=0),
                tile_x_max=max((e.x for e in entries), default=0),
                tile_y_min=min((e.y for e in entries), default=0),
                tile_y_max=max((e.y for e in entries), default=0),
                min_height=min((e.min_height for e in entries), default=0.0),
                max_height=max((e.max_height for e in entries), default=0.0),
                post_spacing_deg=tiling.post_spacing_deg(level),
                post_spacing_m_lat=spacing_lat,
                post_spacing_m_lon_at_centre=spacing_lon))

            log(f"                  {len(entries):,} tile con dato, {written:,} scritte, "
                f"quote {level_summaries[-1].min_height:.1f}..{level_summaries[-1].max_height:.1f} m")

        state.mark_complete("tiles", fingerprint, index_paths,
                            {"levels": [vars(summary) for summary in level_summaries],
                             "written": total_written})

    # ---------------------------------------------------------------- 6 ----
    stage_header(6, "manifest")
    document = manifest_module.build_manifest(
        dataset_name=args.name,
        bbox=(west, south, east, north),
        levels=level_summaries,
        source={
            "description": args.source_description,
            "fileCount": source_info["fileCount"],
            "crs": source_info.get("crs", "")[:200],
            "nativePixelSize": source_resolution,
            "nativeLevel": native_level,
            "resampling": args.resampling,
        },
        vertical=dict(geoid_info.get("transform", {}),
                      interpolationError=geoid_info.get("interpolationError", {}),
                      note=("Quote ELLISSOIDICHE WGS84. Le quote ortometriche del "
                            "sorgente sono state convertite sommando l'ondulazione "
                            "del geoide N, campionata su griglia e interpolata.")),
        pipeline_version=__version__)

    manifest_path = manifest_module.write_manifest(args.output, document)
    log(f"      {manifest_path}")

    total_tiles = sum(summary.tile_count for summary in level_summaries)
    log(f"\nFatto. {total_tiles:,} tile su {len(level_summaries)} livelli in {args.output}")
    log(f"Stima su disco: {human_bytes(total_tiles * tileformat.TILE_BYTES)}")
    return 0


# --- comandi accessori -----------------------------------------------------

def command_fetch(args: argparse.Namespace) -> int:
    if args.bbox:
        bbox = tuple(args.bbox)
    else:
        bbox = fetch_module.NAMED_AREAS[args.area]

    result = fetch_module.fetch_copernicus(
        bbox=bbox, directory=args.output, resolution=args.resolution,
        jobs=args.jobs, dry_run=args.dry_run, log=log)

    if not args.dry_run and result.get("tiles"):
        log("")
        name = args.area if not args.bbox else "area"
        log("Prossimo passo:")
        log(f'    python run.py build -i "{os.path.join(args.output, "*.tif")}" \\')
        log(f'        -o dataset/{name} --name "Copernicus DEM GLO-{args.resolution}" \\')
        log(f'        --source-description "Copernicus DEM GLO-{args.resolution}, '
            f'EPSG:4326, quote EGM2008"')
    return 0 if not result.get("failures") else 1


def command_check_env(args: argparse.Namespace) -> int:
    """Diagnostica completa dell'ambiente. E' il primo comando da lanciare."""
    report = environment.collect()
    print(environment.format_report(report))
    return 0 if report.ready else 3


def command_check_geoid(args: argparse.Namespace) -> int:
    try:
        info = geoid.check_vertical_transform(args.vertical_crs)
    except RuntimeError as error:
        log(str(error))
        return 3
    log(f"Trasformazione verticale disponibile: {args.vertical_crs}")
    log(f"Pipeline PROJ: {info.description}")
    for name, lon, lat, undulation in info.sample_points:
        log(f"  {name:<18} ({lon:9.5f}, {lat:8.5f})  N = {undulation:7.3f} m")
    return 0


def command_inspect(args: argparse.Namespace) -> int:
    header, heights = tileformat.read_tile(args.tile)
    bounds = tiling.tile_bounds(header.level, header.tile_x, header.tile_y)
    log(f"tile   : livello {header.level}, x={header.tile_x}, y={header.tile_y}")
    log(f"formato: v{header.version}, {header.width}x{header.height} float32, "
        f"post riempiti: {'si' if header.has_filled_posts else 'no'}")
    log(f"bbox   : ovest {bounds.west:.6f}  sud {bounds.south:.6f}  "
        f"est {bounds.east:.6f}  nord {bounds.north:.6f}")
    log(f"passo  : {tiling.post_spacing_deg(header.level):.8f} gradi")
    log(f"quote  : header {header.min_height:.2f}..{header.max_height:.2f} m, "
        f"dati {heights.min():.2f}..{heights.max():.2f} m")
    log(f"angoli : NO={heights[0, 0]:.2f}  NE={heights[0, -1]:.2f}  "
        f"SO={heights[-1, 0]:.2f}  SE={heights[-1, -1]:.2f}")
    return 0


def command_verify(args: argparse.Namespace) -> int:
    """
    Controlla un dataset gia' generato.

    I test automatici girano su un sorgente sintetico. Questo comando gira sul
    dataset VERO, che e' quello che poi finisce nel motore: prima di fidarsi di
    35 GB conviene controllarli. Campiona invece di leggere tutto, perche' su
    centinaia di migliaia di tile la lettura completa durerebbe troppo per
    essere una cosa che si fa davvero.
    """
    import random

    root = args.output
    try:
        document = manifest_module.read_manifest(root)
    except FileNotFoundError:
        log(f"Nessun manifest.json in {root}: non e' un dataset GeoWorld.")
        return 2

    log(f"Dataset   : {document.get('datasetName')}")
    log(f"Generato da: {document.get('generator')}")
    vertical = document.get("verticalDatum", {})
    log(f"Datum verticale: {vertical.get('verticalCrs', '?')}")
    box = document["boundingBox"]
    log(f"Bbox      : {box['west']:.5f} {box['south']:.5f} {box['east']:.5f} {box['north']:.5f}")
    log("")

    random.seed(args.seed)
    problems: list[str] = []
    total_tiles = 0
    checked_tiles = 0
    checked_seams = 0

    for entry in document["levels"]:
        level = entry["level"]
        try:
            index = manifest_module.read_level_index(root, level)
        except (FileNotFoundError, ValueError) as error:
            problems.append(f"livello {level}: indice illeggibile ({error})")
            continue

        total_tiles += len(index)
        if entry["tile_count"] != len(index):
            problems.append(f"livello {level}: il manifest dichiara {entry['tile_count']} "
                            f"tile, l'indice ne ha {len(index)}")

        present = {(item.x, item.y): item for item in index}
        sample = random.sample(index, min(args.sample, len(index)))

        for item in sample:
            path = os.path.join(root, tileformat.tile_relative_path(level, item.x, item.y))
            if not os.path.exists(path):
                problems.append(f"{level}/{item.x}/{item.y}: nell'indice ma non su disco")
                continue
            try:
                header, heights = tileformat.read_tile(path)
            except (ValueError, OSError) as error:
                problems.append(f"{level}/{item.x}/{item.y}: illeggibile ({error})")
                continue

            checked_tiles += 1

            if (header.level, header.tile_x, header.tile_y) != (level, item.x, item.y):
                problems.append(f"{level}/{item.x}/{item.y}: l'header dichiara "
                                f"{header.level}/{header.tile_x}/{header.tile_y}")
            if abs(header.min_height - item.min_height) > 1e-3:
                problems.append(f"{level}/{item.x}/{item.y}: min nell'indice "
                                f"{item.min_height:.3f}, nell'header {header.min_height:.3f}")
            import numpy as np

            if not np.isfinite(heights).all():
                problems.append(f"{level}/{item.x}/{item.y}: contiene valori non finiti")

            # Giunzione con la tile a est, se esiste: e' la proprieta' che in
            # Fase 5 decide se il terreno ha crepe o no.
            neighbour = (item.x + 1, item.y)
            if neighbour in present:
                neighbour_path = os.path.join(
                    root, tileformat.tile_relative_path(level, *neighbour))
                if os.path.exists(neighbour_path):
                    _, right = tileformat.read_tile(neighbour_path)
                    checked_seams += 1
                    if not np.array_equal(heights[:, tiling.TILE_CELLS], right[:, 0]):
                        problems.append(
                            f"GIUNZIONE ROTTA fra {level}/{item.x}/{item.y} e "
                            f"{level}/{neighbour[0]}/{neighbour[1]}")

        log(f"  livello {level:2d}: {len(index):>8,} tile, {len(sample)} campionate, "
            f"quote {entry['min_height']:.1f}..{entry['max_height']:.1f} m")

    log("")
    log(f"Totale: {total_tiles:,} tile, {checked_tiles} verificate, "
        f"{checked_seams} giunzioni controllate.")
    log(f"Spazio stimato: {human_bytes(total_tiles * tileformat.TILE_BYTES)}")

    if problems:
        log("")
        log(f"{len(problems)} PROBLEMI:")
        for problem in problems[:30]:
            log(f"  {problem}")
        if len(problems) > 30:
            log(f"  ... e altri {len(problems) - 30}")
        return 1

    log("")
    log("Nessun problema rilevato.")
    return 0


def command_test_vectors(args: argparse.Namespace) -> int:
    tiling.dump_test_vectors(args.output)
    log(f"Vettori di prova dello schema di tiling scritti in {args.output}")
    return 0


# --- parser ---------------------------------------------------------------

# =============================================================================
#  ORTOFOTO (Fase 6)
#
#  Comandi separati da quelli delle quote, non varianti degli stessi. Le due
#  piramidi sono dataset indipendenti: mischiare i comandi porterebbe prima o
#  poi a scrivere immagini dentro un dataset di quote.
# =============================================================================

def command_fetch_imagery(args: argparse.Namespace) -> int:
    bbox = tuple(args.bbox) if args.bbox else fetchimagery.NAMED_AREAS[args.area]
    log(f"Area: ovest {bbox[0]} sud {bbox[1]} est {bbox[2]} nord {bbox[3]}")
    log("")

    try:
        paths = fetchimagery.fetch(
            bbox, args.output,
            year=args.year, months=args.months, max_cloud=args.max_cloud,
            max_nodata=args.max_nodata, area=(None if args.bbox else args.area),
            stream=args.stream, dry_run=args.dry_run,
            download_workers=args.workers,
            cloud_mask=not args.no_cloud_mask, cloud_fillers=args.fillers,
            keep_originals=args.keep_originals, report=log)
    except RuntimeError as error:
        log(f"ERRORE: {error}")
        return 1

    if args.dry_run:
        return 0

    order_file = os.path.join(args.output, fetchimagery.ORDER_FILENAME)
    log("")
    log("Da dare in pasto alla pipeline (l'ordine delle scene conta: vedi il file):")
    log(f"  python run.py build-imagery -i @{order_file} -o dataset/ortofoto")
    if args.stream:
        log("  (GDAL legge dalla rete: comodo per provare, lento su aree grandi)")
    return 0


def command_build_imagery(args: argparse.Namespace) -> int:
    try:
        imagerybuild.build(
            inputs=args.input, output=args.output, work=args.work,
            name=args.name, source_description=args.source_description,
            min_level=args.min_level, max_level=args.max_level,
            quality=args.quality, source_crs=args.source_crs,
            source_nodata=(None if args.src_nodata.lower() == "none"
                           else float(args.src_nodata)),
            report=log)
    except (FileNotFoundError, RuntimeError, ValueError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0


def command_inspect_imagery(args: argparse.Namespace) -> int:
    header, pixels = imageformat.read_tile(args.tile)
    bounds = tiling.tile_bounds(header.level, header.tile_x, header.tile_y)
    log(f"tile    : livello {header.level}, x={header.tile_x}, y={header.tile_y}")
    log(f"formato : v{header.version}, {header.width}x{header.height}, "
        f"payload {header.payload_name} da {header.payload_size} byte")
    log(f"copertura: {header.coverage_percent}%  "
        f"(pixel di riempimento: {'si' if header.has_filled_pixels else 'no'})")
    log(f"bbox    : ovest {bounds.west:.6f}  sud {bounds.south:.6f}  "
        f"est {bounds.east:.6f}  nord {bounds.north:.6f}")
    log(f"pixel   : {imagecut.imagery_pixel_size_deg(header.level):.8f} gradi")
    log(f"colori  : medio RGB {pixels.reshape(-1, 3).mean(axis=0).round(1).tolist()}")
    log(f"angoli  : NO={pixels[0, 0].tolist()}  NE={pixels[0, -1].tolist()}  "
        f"SO={pixels[-1, 0].tolist()}  SE={pixels[-1, -1].tolist()}")
    return 0


def command_verify_imagery(args: argparse.Namespace) -> int:
    """
    Controlla un dataset di ortofoto gia' generato, leggendolo davvero.

    Stessa filosofia di `verify` per le quote: i test automatici girano su un
    sorgente sintetico, questo gira sul dataset vero.
    """
    root = args.output
    failures = 0

    try:
        document = imagerymanifest.read_manifest(root)
    except FileNotFoundError:
        log(f"ERRORE: manca {imagerymanifest.MANIFEST_FILENAME} in {root}")
        return 1

    if document.get("datasetKind") != "imagery":
        log("ERRORE: questo manifest non dichiara un dataset di immagini. "
            "Hai puntato a una piramide di quote?")
        return 1

    log(f"dataset  : {document['datasetName']}")
    log(f"livelli  : {[level['level'] for level in document['levels']]}")

    for level_info in document["levels"]:
        level = level_info["level"]
        entries = imagerymanifest.read_level_index(root, level)

        if len(entries) != level_info["tile_count"]:
            log(f"  livello {level}: FALLITO - indice {len(entries)} voci, "
                f"manifest {level_info['tile_count']}")
            failures += 1
            continue

        # Si legge davvero qualche tile: un indice coerente con un manifest non
        # dimostra che i file esistano e siano decodificabili.
        sample = entries[:: max(1, len(entries) // 8)][:8]
        bad = 0
        for entry in sample:
            path = os.path.join(root, imageformat.tile_relative_path(level, entry.x, entry.y))
            try:
                header, pixels = imageformat.read_tile(path)
            except Exception as error:
                log(f"  livello {level}: tile {entry.x},{entry.y} illeggibile: {error}")
                bad += 1
                continue
            if (header.level, header.tile_x, header.tile_y) != (level, entry.x, entry.y):
                log(f"  livello {level}: tile {entry.x},{entry.y} dichiara "
                    f"{header.level}/{header.tile_x}/{header.tile_y}")
                bad += 1
            if pixels.shape != (imageformat.TILE_PIXELS, imageformat.TILE_PIXELS, 3):
                log(f"  livello {level}: tile {entry.x},{entry.y} ha forma {pixels.shape}")
                bad += 1

        status = "ok" if bad == 0 else f"FALLITO ({bad} problemi)"
        log(f"  livello {level:2d}: {len(entries):7d} tile, "
            f"{level_info['partial_tiles']:5d} parziali, "
            f"{level_info['pixel_size_m_lat']:7.2f} m/pixel   {status}")
        failures += bad

    log("")
    log("TUTTO A POSTO" if failures == 0 else f"{failures} PROBLEMI")
    return 0 if failures == 0 else 1



# =============================================================================
#  STRADE, FERROVIE, PISTE (Fase 8)
#
#  Terzo tipo di dataset, accanto a quote e ortofoto: tile VETTORIALI, che il
#  runtime disegna sul terreno alla risoluzione che serve.
# =============================================================================

def command_fetch_osm(args: argparse.Namespace) -> int:
    try:
        path = fetchosm.fetch(args.area, args.output, dry_run=args.dry_run, report=log)
    except (RuntimeError, ValueError, OSError) as error:
        log(f"ERRORE: {error}")
        return 1
    if args.dry_run:
        return 0

    bbox = fetchosm.AREAS[args.area][1]
    log("")
    log("Da dare in pasto alla pipeline:")
    cut = f" --bbox {bbox[0]} {bbox[1]} {bbox[2]} {bbox[3]}" if bbox else ""
    log(f"  python run.py build-roads -i {path} -o dataset/strade_{args.area}{cut}")
    return 0


def command_build_roads(args: argparse.Namespace) -> int:
    bbox = tuple(args.bbox) if args.bbox else None
    try:
        vectorbuild.build(inputs=args.input, output=args.output, work=args.work,
                          name=args.name, bbox=bbox, min_level=args.min_level,
                          max_level=args.max_level, jobs=args.jobs, report=log)
    except (FileNotFoundError, RuntimeError, ValueError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0


def command_verify_roads(args: argparse.Namespace) -> int:
    try:
        problems = vectorbuild.verify(args.output, report=log)
    except FileNotFoundError as error:
        log(f"ERRORE: {error}")
        return 1
    return 0 if problems == 0 else 1


def command_inspect_roads(args: argparse.Namespace) -> int:
    tile = vectorformat.read_tile(args.tile)
    bounds = tiling.tile_bounds(tile.level, tile.x, tile.y)
    log(f"tile    : livello {tile.level}, x={tile.x}, y={tile.y}")
    log(f"bbox    : ovest {bounds.west:.6f}  sud {bounds.south:.6f}  "
        f"est {bounds.east:.6f}  nord {bounds.north:.6f}")
    log(f"linee   : {len(tile.features)}, punti {tile.point_count}, extent {tile.extent}, "
        f"buffer {tile.buffer}")
    counts: dict[int, int] = {}
    for feature in tile.features:
        counts[feature.class_id] = counts.get(feature.class_id, 0) + 1
    for class_id, number in sorted(counts.items()):
        name = roadclasses.BY_ID[class_id].name if class_id in roadclasses.BY_ID else "?"
        log(f"  {name:14s} {number:6d}")
    return 0



# =============================================================================
#  ACQUA (Fase 9): mare, lagune, laghi, fiumi
# =============================================================================

def command_fetch_water(args: argparse.Namespace) -> int:
    try:
        path = fetchosm.fetch_water(args.output, dry_run=args.dry_run, report=log)
    except (RuntimeError, ValueError, OSError) as error:
        log(f"ERRORE: {error}")
        return 1
    if not args.dry_run:
        log("")
        log("Da dare in pasto alla pipeline (con il terreno e l'estratto OSM delle strade):")
        log(f"  python run.py build-water --osm <estratto.osm.pbf> --sea {path} "
            f"--terrain dataset/terreno -o dataset/acqua")
    return 0


def command_build_water(args: argparse.Namespace) -> int:
    bbox = tuple(args.bbox) if args.bbox else None
    osm = []
    for pattern in args.osm or []:
        matches = sorted(glob.glob(pattern, recursive=True))
        osm.extend(matches if matches else [pattern])
    if not osm and not args.sea:
        log("ERRORE: servono --osm (laghi e fiumi) e/o --sea (il mare)")
        return 1
    try:
        waterbuild.build(osm=osm, sea=args.sea, terrain_root=args.terrain, output=args.output,
                         name=args.name, bbox=bbox, bathymetry=args.bathymetry,
                         min_level=args.min_level, max_level=args.max_level, jobs=args.jobs,
                         work=args.work, report=log)
    except (FileNotFoundError, RuntimeError, ValueError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0


def command_verify_water(args: argparse.Namespace) -> int:
    try:
        problems = waterbuild.verify(args.output, report=log)
    except FileNotFoundError as error:
        log(f"ERRORE: {error}")
        return 1
    return 0 if problems == 0 else 1


def command_inspect_water(args: argparse.Namespace) -> int:
    import numpy as np
    tile = waterformat.read_tile(args.tile)
    bounds = tiling.tile_bounds(tile.level, tile.x, tile.y)
    log(f"tile      : livello {tile.level}, x={tile.x}, y={tile.y}")
    log(f"bbox      : ovest {bounds.west:.6f}  sud {bounds.south:.6f}  "
        f"est {bounds.east:.6f}  nord {bounds.north:.6f}")
    kinds = [name for flag, name in ((waterclasses.TILE_SEA, "mare"), (waterclasses.TILE_LAKE, "lago"),
                                     (waterclasses.TILE_RIVER, "fiume"), (waterclasses.TILE_FLOW, "corrente"),
                                     (waterclasses.TILE_ALL_WATER, "tutta acqua")) if tile.flags & flag]
    log(f"contenuto : {', '.join(kinds) or '-'}")
    sdf = waterformat.bytes_to_sdf(tile.sdf)
    log(f"acqua     : {100.0 * (sdf > 0).mean():.1f}% dei pixel, "
        f"{waterformat.metres_per_pixel(tile.level, tile.y):.2f} m per pixel")
    surface = tile.surface[np.isfinite(tile.surface)]
    if surface.size:
        log(f"superficie: da {surface.min():.1f} a {surface.max():.1f} m (ellissoidica), "
            f"{surface.size} post")
    depth = (tile.surface - tile.bed)[np.isfinite(tile.bed)]
    if depth.size:
        log(f"fondale   : {depth.size} post scavati, profondita' da {depth.min():.1f} a {depth.max():.1f} m")
    log(f"onde      : esposizione massima {tile.wave.max() / 255.0:.2f}")
    if tile.flow_u is not None:
        speed = np.hypot(tile.flow_u.astype(float), tile.flow_v.astype(float)) / waterbuild.FLOW_SCALE
        log(f"corrente  : fino a {speed.max():.2f} m/s")
    return 0


def command_build_vegetation(args: argparse.Namespace) -> int:
    bbox = tuple(args.bbox) if args.bbox else None
    if bbox is None and not args.terrain:
        log("ERRORE: serve --terrain (il dataset del terreno: la sua area) o --bbox")
        return 1
    try:
        vegbuild.build(output=args.output, terrain_root=args.terrain, bbox=bbox, worldcover=args.worldcover,
                       name=args.name, level=args.level, force=args.force, report=log)
    except (FileNotFoundError, RuntimeError, ValueError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0


def command_verify_vegetation(args: argparse.Namespace) -> int:
    try:
        problems = vegbuild.verify(args.output, report=log)
    except (FileNotFoundError, ValueError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0 if problems == 0 else 1


def command_inspect_vegetation(args: argparse.Namespace) -> int:
    import numpy as np
    tile = vegformat.read_tile(args.tile)
    bounds = tiling.tile_bounds(tile.level, tile.x, tile.y)
    log(f"tile      : livello {tile.level}, x={tile.x}, y={tile.y}")
    log(f"bbox      : ovest {bounds.west:.6f}  sud {bounds.south:.6f}  "
        f"est {bounds.east:.6f}  nord {bounds.north:.6f}")
    counts = np.bincount(tile.classes.ravel(), minlength=len(vegclasses.CLASSES))
    total = max(1, int(counts.sum()))
    for cover in vegclasses.CLASSES:
        if counts[cover.id]:
            log(f"  {cover.name:<9} {100.0 * counts[cover.id] / total:5.1f}%  {cover.description}")
    return 0


def command_build_materials(args: argparse.Namespace) -> int:
    bbox = tuple(args.bbox) if args.bbox else None
    try:
        matbuild.build(output=args.output, terrain_root=args.terrain, bbox=bbox, worldcover=args.worldcover,
                       roads_root=args.roads, buildings_root=args.buildings, water_root=args.water,
                       name=args.name, level=args.level, min_level=args.min_level, jobs=args.jobs,
                       force=args.force, report=log)
    except (FileNotFoundError, RuntimeError, ValueError, KeyError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0


def command_verify_materials(args: argparse.Namespace) -> int:
    try:
        problems = matbuild.verify(args.output, report=log)
    except (FileNotFoundError, ValueError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0 if problems == 0 else 1


def command_inspect_materials(args: argparse.Namespace) -> int:
    import numpy as np
    if args.at:
        material, level = matbuild.material_at(args.tile, args.at[0], args.at[1])
        item = matclasses.BY_ID[material]
        log(f"lon {args.at[0]} lat {args.at[1]}: {item.name} ({item.description}), dalla tile del livello {level}")
        log(f"  emissivita' {item.emissivity}, albedo {item.albedo}, vicino infrarosso {item.nir}, "
            f"inerzia termica {item.thermal_inertia:.0f}, radar {item.radar_db} dB")
        return 0
    tile = matformat.read_tile(args.tile)
    bounds = tiling.tile_bounds(tile.level, tile.x, tile.y)
    log(f"tile      : livello {tile.level}, x={tile.x}, y={tile.y}"
        + (f"  (uniforme: {matclasses.BY_ID[tile.uniform].name})" if tile.uniform is not None else ""))
    log(f"bbox      : ovest {bounds.west:.6f}  sud {bounds.south:.6f}  "
        f"est {bounds.east:.6f}  nord {bounds.north:.6f}")
    counts = np.bincount(tile.materials.ravel(), minlength=matclasses.COUNT)
    total = max(1, int(counts.sum()))
    for item in matclasses.MATERIALS:
        if counts[item.id]:
            log(f"  {item.name:<11} {100.0 * counts[item.id] / total:5.1f}%  {item.description}")
    return 0


def command_database(args: argparse.Namespace) -> int:
    if args.run_stage:
        # Uno stadio solo, in un processo suo: lo lancia lo scheduler (--parallel).
        with open(args.options_file, encoding="utf-8") as handle:
            options = dbbuild.options_from_json(handle.read())
        return dbbuild.run_single_stage(options, args.run_stage)
    if args.list_profiles:
        for name, profile in dbbuild.PROFILES.items():
            log(f"  {name:<11} {profile.description}")
        log("  (o --bbox OVEST SUD EST NORD --osm-area REGIONE per un riquadro qualsiasi)")
        return 0
    if args.bbox:
        if not args.osm_area:
            log("ERRORE: con --bbox serve anche --osm-area (l'estratto OpenStreetMap che copre l'area: "
                + ", ".join(sorted(fetchosm.AREAS)) + ")")
            return 2
        profile = dbbuild.Profile(args.profile or "personalizzato", "un riquadro scelto a mano", tuple(args.bbox),
                                  args.osm_area, sea=not args.no_sea)
    else:
        if not args.profile or args.profile not in dbbuild.PROFILES:
            log("ERRORE: scegli un profilo (" + ", ".join(dbbuild.PROFILES) + ") o --bbox. --list-profiles li descrive.")
            return 2
        profile = dbbuild.PROFILES[args.profile]
        if args.no_sea:
            profile = dbbuild.Profile(profile.name, profile.description, profile.bbox, profile.osm_area, sea=False,
                                      imagery_area=profile.imagery_area, notes=profile.notes)
    options = dbbuild.Options(
        profile=profile, output=os.path.abspath(args.output or os.path.join("dataset", profile.name)),
        data=os.path.abspath(args.data),
        jobs=args.jobs, skip=tuple(args.skip), dem=args.dem, dem_vertical_crs=args.dem_vertical_crs,
        imagery_input=args.imagery_input, year=args.year, months=tuple(args.months),
        terrain_max_level=args.terrain_max_level, materials_level=args.materials_level,
        bathymetry=args.bathymetry, update=not args.no_update)
    # Costruire non tocca la rete (la macchina che costruisce puo' essere offline): neanche il piano chiede
    # le dimensioni ai server.
    return dbbuild.run(options, phase=args.phase, dry_run=args.dry_run, redo=tuple(args.redo), only=tuple(args.only),
                       ignore_space=args.ignore_space, parallel=args.parallel,
                       online_plan=args.phase != "costruisci")


REPO_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def command_transfer(args: argparse.Namespace) -> int:
    try:
        portable.transfer(REPO_ROOT, args.destination, include_data=not args.no_data,
                          databases=tuple(args.database), with_binaries=args.with_binaries,
                          with_kit=not args.no_kit, dry_run=args.dry_run, ignore_space=args.ignore_space,
                          report=log)
    except (OSError, portable.TransferError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0


def command_package_unreal(args: argparse.Namespace) -> int:
    try:
        portable.package_unreal(REPO_ROOT, args.profile, args.destination, with_binaries=not args.no_binaries,
                                with_pipeline=args.with_pipeline, dry_run=args.dry_run,
                                ignore_space=args.ignore_space, report=log)
    except (OSError, portable.TransferError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0


def command_build_buildings(args: argparse.Namespace) -> int:
    bbox = tuple(args.bbox) if args.bbox else None
    if bbox is None and not args.terrain:
        log("ERRORE: serve --terrain (il dataset del terreno: la sua area) o --bbox")
        return 1
    try:
        bldbuild.build(output=args.output, osm_paths=args.osm, terrain_root=args.terrain, bbox=bbox,
                       name=args.name, level=args.level, force=args.force, jobs=args.jobs, report=log)
    except (FileNotFoundError, RuntimeError, ValueError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0


def command_verify_buildings(args: argparse.Namespace) -> int:
    try:
        problems = bldbuild.verify(args.output, report=log)
    except (FileNotFoundError, ValueError) as error:
        log(f"ERRORE: {error}")
        return 1
    return 0 if problems == 0 else 1


def command_build_stars(args: argparse.Namespace) -> int:
    try:
        starbuild.build(output=args.output, catalog=args.catalog, max_magnitude=args.max_magnitude, report=log)
    except (FileNotFoundError, RuntimeError, ValueError, OSError) as error:
        log(f"ERRORE: {error}")
        return 1
    log("In Unreal: geo.Sky.Catalog <il file> (o Project Settings -> GeoWorld - Cielo -> Catalogo delle stelle)")
    return 0


def command_demo_entities(args: argparse.Namespace) -> int:
    if args.fixture:
        entitygen.main_fixture(args.fixture)
        log(f"Scritta la fixture dei test C++: {args.fixture}")
        return 0
    try:
        frames = entitygen.run_demo(centre_lat=args.lat, centre_lon=args.lon, rate=args.rate,
                                    duration=args.duration, name=args.name, crowd=args.crowd, report=log)
    except (ValueError, RuntimeError, OSError) as error:
        log(f"ERRORE: {error}")
        return 1
    log(f"Scritte {frames} fotografie.")
    return 0


def command_demo_cigi(args: argparse.Namespace) -> int:
    if args.fixture:
        cigi.main_fixture(args.fixture)
        log(f"Scritto il messaggio di prova per i test C++: {args.fixture}")
        return 0
    try:
        sent, received = cigi.run_demo(ig_host=args.ig, ig_port=args.port, reply_port=args.reply_port, rate=args.rate,
                                       duration=args.duration, centre_lat=args.lat, centre_lon=args.lon, report=log)
    except (ValueError, OSError) as error:
        log(f"ERRORE: {error}")
        return 1
    log(f"Mandati {sent} messaggi, ricevute {received} risposte.")
    return 0


def command_demo_dis(args: argparse.Namespace) -> int:
    try:
        sent, received = dis.run_demo(to=args.to, port=args.port, rate=args.rate, duration=args.duration,
                                      exercise=args.exercise, centre_lat=args.lat, centre_lon=args.lon, report=log)
    except (ValueError, OSError) as error:
        log(f"ERRORE: {error}")
        return 1
    log(f"Mandate {sent} PDU, ricevute {received} Entity State di altri.")
    return 0


def command_convert_models(args: argparse.Namespace) -> int:
    tools = modelconvert.find_tools(osgconv=args.osgconv, fbx2gltf=args.fbx2gltf, blender=args.blender)
    try:
        result = modelconvert.convert(args.source, output_dir=args.output, tools=tools, osg_format=args.osg_format,
                                      force=args.force, dry_run=args.dry_run, report=log)
    except (FileNotFoundError, ValueError, OSError) as error:
        log(f"ERRORE: {error}")
        return 1
    if result.converted and not args.dry_run:
        log("In Unreal: geo.Entities.ModelFolder <la cartella> e, nella tabella dei modelli, i nomi .flt/.glb nuovi.")
    return 0 if result.ok else 1


def command_inspect_buildings(args: argparse.Namespace) -> int:
    from collections import Counter
    tile = bldformat.read_tile(args.tile)
    bounds = tiling.tile_bounds(tile.level, tile.x, tile.y)
    log(f"tile      : livello {tile.level}, x={tile.x}, y={tile.y}")
    log(f"bbox      : ovest {bounds.west:.6f}  sud {bounds.south:.6f}  "
        f"est {bounds.east:.6f}  nord {bounds.north:.6f}")
    names = {item.id: item.name for item in bldclasses.CLASSES}
    roofs = {value: key for key, value in bldclasses.ROOF_SHAPES.items()}
    classes = Counter(names.get(building.building_class, "?") for building in tile.buildings)
    log(f"edifici   : {len(tile.buildings)}  " + ", ".join(f"{name} {count}" for name, count in classes.most_common()))
    heights = sorted(building.height_dm / 10.0 for building in tile.buildings)
    if heights:
        log(f"altezze   : da {heights[0]:.1f} a {heights[-1]:.1f} m, mediana {heights[len(heights) // 2]:.1f} m")
    for building in tile.buildings[:args.show]:
        log(f"  {names.get(building.building_class, '?'):<12} {building.height_dm / 10.0:5.1f} m, "
            f"{building.levels} piani, tetto {roofs.get(building.roof, '?')}, "
            f"{len(building.rings[0])} vertici, {len(building.rings) - 1} cortili, "
            f"osm {building.osm_id & ((1 << 62) - 1)}"
            + (f", Q{building.wikidata}" if building.wikidata else "")
            + (" (parte)" if building.flags & bldclasses.FLAG_PART else "")
            + (" (contorno con le parti: non si disegna)" if building.flags & bldclasses.FLAG_OUTLINE else ""))
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="geoworld-pipeline",
        description="Da GeoTIFF TINITALY a piramide di tile di quote per GeoWorld.")
    subparsers = parser.add_subparsers(dest="command", required=True)

    build = subparsers.add_parser("build", help="esegue la pipeline completa")
    build.add_argument("-i", "--input", nargs="+", required=True,
                       help="DEM sorgente (accetta glob, es. 'tinitaly/*.tif'; '**' scende "
                            "nelle sottocartelle, es. 'dted/**/*.dt2')")
    build.add_argument("-o", "--output", required=True, help="cartella radice del dataset")
    build.add_argument("--work", help="cartella degli intermedi (default: <output>/_work)")
    build.add_argument("--name", default="senza nome",
                       help="nome del dataset, finisce nel manifest")
    build.add_argument("--source-description", default="non dichiarata",
                       help="provenienza dei dati, finisce nel manifest")
    build.add_argument("--bbox", nargs=4, type=float, metavar=("OVEST", "SUD", "EST", "NORD"),
                       help="solo quest'area (default: tutta l'area dei sorgenti)")
    build.add_argument("--min-level", type=int, default=0)
    build.add_argument("--max-level", type=int, default=None,
                       help="default: il livello che eguaglia la risoluzione nativa del sorgente")
    build.add_argument("--vertical-crs", default=geoid.VERTICAL_CRS_EGM2008,
                       help=f"datum verticale del sorgente (default {geoid.VERTICAL_CRS_EGM2008} = EGM2008; "
                            f"{geoid.VERTICAL_CRS_EGM96} = EGM96)")
    build.add_argument("--geoid-spacing", type=float, default=None,
                       help="passo della griglia di ondulazione in gradi. Per default viene "
                            "scelto come sottomultiplo intero del passo nativo della griglia "
                            "geoidica (1/96 per EGM2008), perche' l'errore di ricampionamento "
                            "dipende dall'allineamento e non dalla finezza. Impostalo solo se "
                            "sai cosa stai facendo.")
    build.add_argument("--max-geoid-error", type=float, default=0.01,
                       help="errore massimo tollerato sull'interpolazione di N, in metri")
    build.add_argument("--source-crs", default=None,
                       help="CRS del sorgente, se i file non lo dichiarano "
                            "(es. EPSG:32632 per i grid ESRI ASCII di TINITALY)")
    build.add_argument("--resampling", default="bilinear",
                       choices=["near", "bilinear", "cubic", "cubicspline", "lanczos", "average"])
    build.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    build.add_argument("--force-tiles", action="store_true",
                       help="riscrive le tile anche se gia' presenti")
    build.add_argument("--redo", nargs="*", default=[], choices=STAGES,
                       help="invalida gli stadi indicati e li riesegue")
    build.set_defaults(func=command_build)

    fetch = subparsers.add_parser(
        "fetch", help="scarica un DEM pubblico (Copernicus GLO-30) per un'area")
    area_group = fetch.add_mutually_exclusive_group()
    area_group.add_argument("--area", default="test",
                            choices=sorted(fetch_module.NAMED_AREAS),
                            help="area predefinita (default: test, una sola tile su Roma)")
    area_group.add_argument("--bbox", nargs=4, type=float,
                            metavar=("OVEST", "SUD", "EST", "NORD"))
    fetch.add_argument("-o", "--output", required=True, help="cartella di destinazione")
    fetch.add_argument("--resolution", type=int, default=30, choices=[30, 90])
    fetch.add_argument("--jobs", type=int, default=6)
    fetch.add_argument("--dry-run", action="store_true",
                       help="elenca le tile e quanto pesano, senza scaricare")
    fetch.set_defaults(func=command_fetch)

    subparsers.add_parser(
        "check-env",
        help="diagnostica l'ambiente (GDAL, PROJ, griglie geoidiche)"
    ).set_defaults(func=command_check_env)

    check = subparsers.add_parser("check-geoid",
                                  help="verifica che la griglia geoidica sia disponibile")
    check.add_argument("--vertical-crs", default=geoid.VERTICAL_CRS_EGM2008)
    check.set_defaults(func=command_check_geoid)

    verify = subparsers.add_parser(
        "verify", help="controlla un dataset gia' generato (indici, header, giunzioni)")
    verify.add_argument("-o", "--output", required=True, help="cartella radice del dataset")
    verify.add_argument("--sample", type=int, default=150,
                        help="tile da campionare per livello (default 150)")
    verify.add_argument("--seed", type=int, default=0)
    verify.set_defaults(func=command_verify)

    inspect = subparsers.add_parser("inspect", help="stampa il contenuto di una tile")
    inspect.add_argument("tile")
    inspect.set_defaults(func=command_inspect)

    vectors = subparsers.add_parser(
        "test-vectors", help="scrive i vettori di prova dello schema di tiling per il C++")
    vectors.add_argument("-o", "--output", default="tiling_vectors.json")
    vectors.set_defaults(func=command_test_vectors)

    # --- ortofoto ----------------------------------------------------------
    fetch_img = subparsers.add_parser(
        "fetch-imagery",
        help="scarica ortofoto Sentinel-2 (10 m, libere) per un'area")
    img_area = fetch_img.add_mutually_exclusive_group()
    img_area.add_argument("--area", default="test",
                          choices=sorted(fetchimagery.NAMED_AREAS),
                          help="area predefinita (default: test, un pezzo di Roma). "
                               "'italia' usa un contorno della penisola e delle isole per "
                               "non scaricare il mare: ~90 quadrati, ~20-25 GB")
    img_area.add_argument("--bbox", nargs=4, type=float,
                          metavar=("OVEST", "SUD", "EST", "NORD"))
    fetch_img.add_argument("-o", "--output", required=True, help="cartella di destinazione")
    fetch_img.add_argument("--year", type=int, default=2024)
    fetch_img.add_argument("--months", type=int, nargs="+", default=[6, 7, 8],
                           help="mesi in cui cercare (default: estate, poche nuvole)")
    fetch_img.add_argument("--max-cloud", type=float, default=10.0,
                           help="copertura nuvolosa massima accettata, in percentuale")
    fetch_img.add_argument("--max-nodata", type=float, default=1.0,
                           help="parte vuota massima di una scena principale, in percentuale "
                                "(le scene al bordo della striscia del satellite sono coperte a meta')")
    fetch_img.add_argument("--stream", action="store_true",
                           help="non scaricare: restituisce percorsi /vsicurl/ che GDAL "
                                "legge dalla rete leggendo solo le finestre che servono")
    fetch_img.add_argument("--dry-run", action="store_true",
                           help="non scaricare niente: dice quali scene e quanti GB")
    fetch_img.add_argument("--workers", type=int, default=4,
                           help="download in parallelo (default 4)")
    fetch_img.add_argument("--no-cloud-mask", action="store_true",
                           help="non togliere le nuvole (di default si usa la classificazione SCL "
                                "di Sentinel-2 e si riempiono i buchi con altre date)")
    fetch_img.add_argument("--fillers", type=int, default=2,
                           help="scene in piu' per quadrato, per riempire i buchi delle nuvole (default 2)")
    fetch_img.add_argument("--keep-originals", action="store_true",
                           help="tieni anche i TCI originali, con le nuvole (di default si cancellano)")
    fetch_img.set_defaults(func=command_fetch_imagery)

    build_img = subparsers.add_parser(
        "build-imagery", help="costruisce la piramide di ortofoto")
    build_img.add_argument("-i", "--input", nargs="+", required=True,
                           help="raster sorgente. QUALUNQUE formato che GDAL sappia leggere: "
                                "GeoTIFF, JPEG2000, ECW se il driver c'e', anche /vsicurl/. "
                                "Accetta glob, es. 'ortofoto/*.tif', e @elenco.txt: un file "
                                "per riga, nell'ordine del mosaico (lo scrive fetch-imagery)")
    build_img.add_argument("-o", "--output", required=True, help="cartella radice del dataset")
    build_img.add_argument("--work", help="cartella degli intermedi (default: <output>/_work)")
    build_img.add_argument("--name", default="senza nome")
    build_img.add_argument("--source-description", default="non dichiarata")
    build_img.add_argument("--min-level", type=int, default=0)
    build_img.add_argument("--max-level", type=int, default=None,
                           help="default: il livello che eguaglia la risoluzione della sorgente. "
                                "A parita' di livello un'immagine e' il doppio piu' fine di un "
                                "terreno, perche' 256 pixel contro 128 celle")
    build_img.add_argument("--quality", type=int, default=imageformat.DEFAULT_QUALITY,
                           help="qualita' JPEG (default 85)")
    build_img.add_argument("--source-crs", default=None,
                           help="CRS del sorgente, se i file non lo dichiarano")
    build_img.add_argument("--src-nodata", default="0",
                           help="valore che nei sorgenti significa 'nessun dato' "
                                "(default 0, la convenzione di Sentinel-2). Usa 'none' "
                                "se nelle tue ortofoto il nero e' un colore vero")
    build_img.set_defaults(func=command_build_imagery)

    verify_img = subparsers.add_parser(
        "verify-imagery", help="controlla un dataset di ortofoto gia' generato")
    verify_img.add_argument("-o", "--output", required=True)
    verify_img.set_defaults(func=command_verify_imagery)

    inspect_img = subparsers.add_parser(
        "inspect-imagery", help="stampa il contenuto di una tile di immagine")
    inspect_img.add_argument("tile")
    inspect_img.set_defaults(func=command_inspect_imagery)

    # --- Fase 8: strade, ferrovie, piste ---------------------------------
    fetch_osm = subparsers.add_parser(
        "fetch-osm", help="scarica un estratto OpenStreetMap da Geofabrik")
    fetch_osm.add_argument("--area", default="torino", choices=sorted(fetchosm.AREAS),
                           help="regione da scaricare (torino = nord-ovest, da tagliare)")
    fetch_osm.add_argument("-o", "--output", required=True, help="cartella di destinazione")
    fetch_osm.add_argument("--dry-run", action="store_true",
                           help="dice solo quanto pesa, senza scaricare")
    fetch_osm.set_defaults(func=command_fetch_osm)

    build_roads = subparsers.add_parser(
        "build-roads", help="da estratto OSM a tile vettoriali di strade e ferrovie")
    build_roads.add_argument("-i", "--input", nargs="+", required=True,
                             help="file .osm.pbf o .osm (accetta glob)")
    build_roads.add_argument("-o", "--output", required=True, help="cartella radice del dataset")
    build_roads.add_argument("--work", help="cartella degli intermedi (default: <output>/_work)")
    build_roads.add_argument("--name", default="OpenStreetMap")
    build_roads.add_argument("--bbox", nargs=4, type=float,
                             metavar=("OVEST", "SUD", "EST", "NORD"),
                             help="tiene solo le linee che toccano quest'area")
    build_roads.add_argument("--min-level", type=int, default=vectorbuild.DEFAULT_MIN_LEVEL,
                             help="primo livello (default 10, ~20 km: autostrade e ferrovie)")
    build_roads.add_argument("--max-level", type=int, default=vectorbuild.DEFAULT_MAX_LEVEL,
                             help="ultimo livello (default 13, ~2 km: tutto)")
    build_roads.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    build_roads.set_defaults(func=command_build_roads)

    verify_roads = subparsers.add_parser(
        "verify-roads", help="controlla un dataset di strade gia' generato")
    verify_roads.add_argument("-o", "--output", required=True)
    verify_roads.set_defaults(func=command_verify_roads)

    inspect_roads = subparsers.add_parser(
        "inspect-roads", help="stampa il contenuto di una tile vettoriale")
    inspect_roads.add_argument("tile")
    inspect_roads.set_defaults(func=command_inspect_roads)

    # --- Fase 9: acqua -----------------------------------------------------
    fetch_water = subparsers.add_parser(
        "fetch-water", help="scarica i poligoni del mare (osmdata.openstreetmap.de, ~850 MB)")
    fetch_water.add_argument("-o", "--output", required=True, help="cartella di destinazione")
    fetch_water.add_argument("--dry-run", action="store_true", help="dice solo quanto pesa")
    fetch_water.set_defaults(func=command_fetch_water)

    build_water = subparsers.add_parser(
        "build-water", help="da OSM, poligoni del mare e terreno a tile d'acqua")
    build_water.add_argument("--osm", nargs="+", help="estratti .osm.pbf o .osm (laghi, fiumi, canali)")
    build_water.add_argument("--sea", help="poligoni del mare: lo zip di fetch-water, o .shp/.gpkg")
    build_water.add_argument("--terrain", required=True,
                             help="dataset del TERRENO: quote dei laghi, profilo dei fiumi, tile da coprire")
    build_water.add_argument("-o", "--output", required=True, help="cartella radice del dataset d'acqua")
    build_water.add_argument("--work", help="cartella degli intermedi (default: <output>/_work)")
    build_water.add_argument("--name", default="acqua")
    build_water.add_argument("--bbox", nargs=4, type=float, metavar=("OVEST", "SUD", "EST", "NORD"),
                             help="solo quest'area")
    build_water.add_argument("--bathymetry", help="batimetria (EMODnet, GEBCO) in GeoTIFF: il fondale vero del mare")
    build_water.add_argument("--min-level", type=int, help="primo livello (default: quello del terreno)")
    build_water.add_argument("--max-level", type=int, help="ultimo livello (default: quello del terreno)")
    build_water.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    build_water.set_defaults(func=command_build_water)

    verify_water = subparsers.add_parser("verify-water", help="controlla un dataset d'acqua")
    verify_water.add_argument("-o", "--output", required=True)
    verify_water.set_defaults(func=command_verify_water)

    inspect_water = subparsers.add_parser("inspect-water", help="stampa il contenuto di una tile d'acqua")
    inspect_water.add_argument("tile")
    inspect_water.set_defaults(func=command_inspect_water)

    build_veg = subparsers.add_parser(
        "build-vegetation", help="da ESA WorldCover (10 m, letto dalla rete a pezzi) a tile di vegetazione")
    build_veg.add_argument("--terrain", help="dataset del TERRENO: la sua area")
    build_veg.add_argument("--bbox", nargs=4, type=float, metavar=("OVEST", "SUD", "EST", "NORD"),
                           help="quest'area invece di quella del terreno")
    build_veg.add_argument("--worldcover", help="cartella (o file) WorldCover gia' scaricati: senza, si leggono dalla rete")
    build_veg.add_argument("-o", "--output", required=True, help="cartella radice del dataset di vegetazione")
    build_veg.add_argument("--name", default="vegetazione")
    build_veg.add_argument("--level", type=int, default=vegbuild.DEFAULT_LEVEL,
                           help=f"livello delle tile (default {vegbuild.DEFAULT_LEVEL}: 2,4 km, pixel da ~10 m)")
    build_veg.add_argument("--force", action="store_true", help="rifa' anche i blocchi gia' fatti")
    build_veg.set_defaults(func=command_build_vegetation)

    verify_veg = subparsers.add_parser("verify-vegetation", help="controlla un dataset di vegetazione")
    verify_veg.add_argument("-o", "--output", required=True)
    verify_veg.set_defaults(func=command_verify_vegetation)

    inspect_veg = subparsers.add_parser("inspect-vegetation", help="stampa il contenuto di una tile di vegetazione")
    inspect_veg.add_argument("tile")
    inspect_veg.set_defaults(func=command_inspect_vegetation)

    build_bld = subparsers.add_parser(
        "build-buildings", help="da un estratto OSM (sagome, altezze, tetti) a tile di edifici")
    build_bld.add_argument("--osm", nargs="+", required=True, help="estratto OpenStreetMap .osm.pbf (geoworld fetch-osm)")
    build_bld.add_argument("--terrain", help="dataset del TERRENO: la sua area")
    build_bld.add_argument("--bbox", nargs=4, type=float, metavar=("OVEST", "SUD", "EST", "NORD"),
                           help="quest'area invece di quella del terreno")
    build_bld.add_argument("-o", "--output", required=True, help="cartella radice del dataset di edifici")
    build_bld.add_argument("--name", default="edifici")
    build_bld.add_argument("--level", type=int, default=bldbuild.DEFAULT_LEVEL,
                           help=f"livello delle tile (default {bldbuild.DEFAULT_LEVEL}: ~600 m)")
    build_bld.add_argument("--force", action="store_true", help="rifa' tutto, anche la lettura del file OSM")
    build_bld.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2),
                           help="quanti blocchi insieme (processi)")
    build_bld.set_defaults(func=command_build_buildings)

    verify_bld = subparsers.add_parser("verify-buildings", help="controlla un dataset di edifici")
    verify_bld.add_argument("-o", "--output", required=True)
    verify_bld.set_defaults(func=command_verify_buildings)

    build_mat = subparsers.add_parser(
        "build-materials",
        help="sensori: i materiali del suolo (asfalto, tetti, acqua, roccia...) da WorldCover e dagli strati del database")
    build_mat.add_argument("--terrain", required=True, help="dataset del TERRENO: l'area, le quote, la pendenza")
    build_mat.add_argument("--water", help="dataset dell'ACQUA: mare e acque interne con la riva che si disegna")
    build_mat.add_argument("--roads", help="dataset delle STRADE: asfalto, sterrato, ferrovie, piste")
    build_mat.add_argument("--buildings", help="dataset degli EDIFICI: i tetti")
    build_mat.add_argument("--bbox", nargs=4, type=float, metavar=("OVEST", "SUD", "EST", "NORD"),
                           help="quest'area invece di quella del terreno")
    build_mat.add_argument("--worldcover", help="cartella (o file) WorldCover gia' scaricati: senza, si leggono dalla rete")
    build_mat.add_argument("-o", "--output", required=True, help="cartella radice del dataset dei materiali")
    build_mat.add_argument("--name", default="materiali")
    build_mat.add_argument("--level", type=int, default=matbuild.DEFAULT_LEVEL,
                           help=f"il livello piu' fine (default {matbuild.DEFAULT_LEVEL}: pixel da ~4,7 m)")
    build_mat.add_argument("--min-level", type=int, default=matbuild.DEFAULT_MIN_LEVEL,
                           help=f"il piu' grossolano (default {matbuild.DEFAULT_MIN_LEVEL}: tile da ~80 km)")
    build_mat.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    build_mat.add_argument("--force", action="store_true", help="rifa' anche i blocchi gia' fatti")
    build_mat.set_defaults(func=command_build_materials)

    verify_mat = subparsers.add_parser("verify-materials", help="controlla un dataset dei materiali")
    verify_mat.add_argument("-o", "--output", required=True)
    verify_mat.set_defaults(func=command_verify_materials)

    inspect_mat = subparsers.add_parser(
        "inspect-materials", help="i materiali di una tile, o (con --at) il materiale in un punto di un dataset")
    inspect_mat.add_argument("tile", help="una tile .gmt, o con --at la cartella del dataset")
    inspect_mat.add_argument("--at", nargs=2, type=float, metavar=("LON", "LAT"))
    inspect_mat.set_defaults(func=command_inspect_materials)

    database = subparsers.add_parser(
        "database",
        help="TUTTO IN UN COMANDO: scarica e costruisce un database (terreno, ortofoto, strade, acqua, "
             "vegetazione, edifici, materiali) per un profilo: esempio, torino, una regione, italia")
    database.add_argument("profile", nargs="?", help="esempio, torino, nord-ovest, nord-est, centro, sud, sicilia, "
                                                     "sardegna, italia (--list-profiles li descrive)")
    database.add_argument("-o", "--output", help="la cartella del database (default dataset/<profilo>)")
    database.add_argument("--data", default="dati", help="dove stanno (e si scaricano) i dati di partenza, condivisi "
                                                       "fra i database (default dati)")
    database.add_argument("--bbox", nargs=4, type=float, metavar=("OVEST", "SUD", "EST", "NORD"),
                          help="un riquadro qualsiasi invece di un profilo (serve --osm-area)")
    database.add_argument("--osm-area", choices=sorted(fetchosm.AREAS),
                          help="con --bbox: l'estratto OpenStreetMap che copre l'area")
    database.add_argument("--no-sea", action="store_true", help="l'area non tocca il mare (niente poligoni del mare)")
    database.add_argument("--skip", nargs="+", default=[], choices=dbbuild.OPTIONAL_LAYERS,
                          help="strati da non fare (il terreno c'e' sempre)")
    database.add_argument("--dem", nargs="+", help="i TUOI DEM invece del Copernicus (glob, es. 'D:/tinitaly/*.tif')")
    database.add_argument("--dem-vertical-crs", default=geoid.VERTICAL_CRS_EGM2008,
                          help=f"il datum verticale dei tuoi DEM (default {geoid.VERTICAL_CRS_EGM2008}, EGM2008; "
                               f"DTED: {geoid.VERTICAL_CRS_EGM96})")
    database.add_argument("--imagery-input", nargs="+",
                          help="le TUE ortofoto invece di Sentinel-2 (glob o @elenco.txt)")
    database.add_argument("--year", type=int, default=2024, help="l'anno delle scene Sentinel-2 (default 2024)")
    database.add_argument("--months", type=int, nargs="+", default=[6, 7, 8], help="i mesi (default 6 7 8)")
    database.add_argument("--terrain-max-level", type=int, help="il livello piu' fine del terreno (default: dal DEM)")
    database.add_argument("--materials-level", type=int, default=matbuild.DEFAULT_LEVEL,
                          help=f"il livello piu' fine dei materiali (default {matbuild.DEFAULT_LEVEL})")
    database.add_argument("--bathymetry", help="batimetria (EMODnet, GEBCO) per il fondale del mare")
    database.add_argument("--jobs", type=int, default=max(1, os.cpu_count() or 2),
                          help="i processori da usare in tutto (default: tutti); si dividono fra gli stadi che "
                               "girano insieme")
    database.add_argument("--parallel", type=int, default=3,
                          help="quanti stadi insieme, quando non si aspettano (default 3: ortofoto, strade e terreno "
                               "insieme, poi acqua, vegetazione ed edifici). 1 = uno alla volta. Con poca RAM "
                               "(l'Italia intera) meglio 2")
    database.add_argument("--run-stage", choices=dbbuild.STAGES, help=argparse.SUPPRESS)
    database.add_argument("--options-file", help=argparse.SUPPRESS)
    database.add_argument("--phase", choices=sorted(dbbuild.PHASES), default="tutto",
                          help="scarica: solo i dati di partenza (o quelli cambiati sul server); costruisci: solo gli "
                               "strati (o quelli con ingressi cambiati); tutto (default): le due di fila")
    database.add_argument("--no-update", action="store_true",
                          help="non chiede al server se OpenStreetMap e il mare sono cambiati: usa quello che c'e'")
    database.add_argument("--dry-run", action="store_true", help="solo il piano: cosa si scarica, quanto pesa, quanto disco")
    database.add_argument("--redo", nargs="+", default=[], choices=dbbuild.STAGES, help="rifa' questi strati da capo")
    database.add_argument("--only", nargs="+", default=[], choices=dbbuild.STAGES, help="fa solo questi stadi")
    database.add_argument("--ignore-space", action="store_true", help="va avanti anche se lo spazio stimato non basta")
    database.add_argument("--list-profiles", action="store_true", help="elenca i profili e basta")
    database.set_defaults(func=command_database)

    transfer = subparsers.add_parser(
        "trasferisci",
        help="copia il progetto (codice, Unreal), l'ambiente Python pronto, il kit offline e i dati in un'altra "
             "cartella (la chiavetta, o dalla chiavetta alla macchina): solo quello che e' cambiato")
    transfer.add_argument("destination", help="dove (es. E:\\GeoWorld, o D:\\GeoWorld dalla chiavetta)")
    transfer.add_argument("--no-data", action="store_true", help="senza i dati scaricati")
    transfer.add_argument("--database", nargs="+", default=[], help="porta anche questi database costruiti")
    transfer.add_argument("--with-binaries", action="store_true", help="anche i Binaries compilati di Unreal")
    transfer.add_argument("--no-kit", action="store_true", help="senza il kit per ricreare l'ambiente offline")
    transfer.add_argument("--dry-run", action="store_true", help="dice cosa copierebbe, senza copiare")
    transfer.add_argument("--ignore-space", action="store_true", help="non controlla lo spazio libero")
    transfer.set_defaults(func=command_transfer)

    unreal_package = subparsers.add_parser(
        "pacchetto-unreal",
        help="il progetto Unreal con un database costruito (Database\\<profilo>) che si apre da solo al Play")
    unreal_package.add_argument("profile", help="il database costruito (Pipeline\\dataset\\<profilo>)")
    unreal_package.add_argument("destination", help="dove (es. F:\\GeoWorld-Unreal)")
    unreal_package.add_argument("--no-binaries", action="store_true",
                                help="senza i Binaries compilati (chi lo apre compila)")
    unreal_package.add_argument("--with-pipeline", action="store_true", help="anche la pipeline (il codice)")
    unreal_package.add_argument("--dry-run", action="store_true", help="dice cosa copierebbe, senza copiare")
    unreal_package.add_argument("--ignore-space", action="store_true", help="non controlla lo spazio libero")
    unreal_package.set_defaults(func=command_package_unreal)

    build_stars = subparsers.add_parser(
        "build-stars", help="le stelle vere: dal catalogo di Yale (9.110 stelle, scaricato dal CDS) a un file .gst")
    build_stars.add_argument("-o", "--output", required=True,
                             help="il file delle stelle (es. D:/GeoData/stars.gst) o una cartella (ci mette stars.gst)")
    build_stars.add_argument("--catalog", help="il catalogo V/50 gia' scaricato (catalog.gz): senza, si scarica")
    build_stars.add_argument("--max-magnitude", type=float, default=starbuild.DEFAULT_MAX_MAGNITUDE,
                             help=f"fin dove (default {starbuild.DEFAULT_MAX_MAGNITUDE}: tutte quelle a occhio nudo)")
    build_stars.set_defaults(func=command_build_stars)

    demo = subparsers.add_parser(
        "demo-entities", help="Fase 7: aerei, un elicottero e auto finti in memoria condivisa, per geo.Entities.Listen")
    demo.add_argument("--lat", type=float, default=entitygen.DEFAULT_CENTRE[0],
                      help=f"il centro della scena (default {entitygen.DEFAULT_CENTRE[0]}, Torino)")
    demo.add_argument("--lon", type=float, default=entitygen.DEFAULT_CENTRE[1])
    demo.add_argument("--rate", type=float, default=10.0, help="fotografie al secondo (default 10)")
    demo.add_argument("--duration", type=float, help="per quanti secondi (default: finche' non lo fermi con Ctrl+C)")
    demo.add_argument("--crowd", type=int, default=0, help="quante auto in piu' entro 20 km (per provare il carico)")
    demo.add_argument("--name", default=entitygen.NAME, help=f"il nome della memoria (default {entitygen.NAME})")
    demo.add_argument("--fixture", help="invece di girare, scrive la fixture dei test C++ in questo file")
    demo.set_defaults(func=command_demo_entities)

    demo_cigi = subparsers.add_parser(
        "demo-cigi", help="CIGI: un host finto (aerei, elicottero, auto, un carro) che manda la scena a geo.Cigi.Listen")
    demo_cigi.add_argument("--ig", default="127.0.0.1", help="l'indirizzo dell'IG, cioe' del PC con Unreal (default 127.0.0.1)")
    demo_cigi.add_argument("--port", type=int, default=cigi.IG_PORT, help=f"la porta dell'IG (default {cigi.IG_PORT})")
    demo_cigi.add_argument("--reply-port", type=int, default=cigi.HOST_PORT,
                           help=f"dove ascoltare le risposte (default {cigi.HOST_PORT})")
    demo_cigi.add_argument("--rate", type=float, default=60.0, help="frame al secondo (default 60)")
    demo_cigi.add_argument("--duration", type=float, help="per quanti secondi (default: finche' non lo fermi con Ctrl+C)")
    demo_cigi.add_argument("--lat", type=float, default=entitygen.DEFAULT_CENTRE[0],
                           help=f"il centro della scena (default {entitygen.DEFAULT_CENTRE[0]}, Torino)")
    demo_cigi.add_argument("--lon", type=float, default=entitygen.DEFAULT_CENTRE[1])
    demo_cigi.add_argument("--fixture", help="invece di girare, scrive il messaggio di prova dei test C++ in questo file")
    demo_cigi.set_defaults(func=command_demo_cigi)

    demo_dis = subparsers.add_parser(
        "demo-dis", help="DIS: una rete finta (aerei, elicottero, auto, un carro che spara) per geo.Dis.Listen")
    demo_dis.add_argument("--to", default="255.255.255.255",
                          help="dove mandare: broadcast (default), un indirizzo (127.0.0.1 sulla stessa macchina) o un gruppo multicast")
    demo_dis.add_argument("--port", type=int, default=dis.DIS_PORT, help=f"la porta (default {dis.DIS_PORT})")
    demo_dis.add_argument("--exercise", type=int, default=1, help="l'esercitazione (default 1)")
    demo_dis.add_argument("--rate", type=float, default=5.0, help="Entity State al secondo per entita' (default 5)")
    demo_dis.add_argument("--duration", type=float, help="per quanti secondi (default: finche' non lo fermi con Ctrl+C)")
    demo_dis.add_argument("--lat", type=float, default=entitygen.DEFAULT_CENTRE[0],
                          help=f"il centro della scena (default {entitygen.DEFAULT_CENTRE[0]}, Torino)")
    demo_dis.add_argument("--lon", type=float, default=entitygen.DEFAULT_CENTRE[1])
    demo_dis.set_defaults(func=command_demo_dis)

    convert = subparsers.add_parser(
        "convert-models",
        help="modelli: converte .ive/.osgb (osgconv -> .flt) e .fbx/.dae/.3ds/.blend... (FBX2glTF o Blender -> .glb)")
    convert.add_argument("source", help="la cartella dei modelli (anche il database intero: si cammina nelle sottocartelle)")
    convert.add_argument("-o", "--output",
                         help="dove scrivere (rifa' le sottocartelle e copia le texture); senza: accanto agli originali")
    convert.add_argument("--osg-format", choices=("flt", "obj"), default="flt",
                         help="in cosa convertire i file di OpenSceneGraph (default flt: conserva DOF, switch e LOD)")
    convert.add_argument("--osgconv", help="il percorso di osgconv (se non e' nel PATH)")
    convert.add_argument("--fbx2gltf", help="il percorso di FBX2glTF (se non e' nel PATH)")
    convert.add_argument("--blender", help="il percorso di blender.exe (se non si trova da solo)")
    convert.add_argument("--force", action="store_true", help="riconverte anche quelli gia' aggiornati")
    convert.add_argument("--dry-run", action="store_true", help="dice cosa farebbe, senza farlo")
    convert.set_defaults(func=command_convert_models)

    inspect_bld = subparsers.add_parser("inspect-buildings", help="stampa il contenuto di una tile di edifici")
    inspect_bld.add_argument("tile")
    inspect_bld.add_argument("--show", type=int, default=10, help="quanti edifici elencare")
    inspect_bld.set_defaults(func=command_inspect_buildings)

    return parser



def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
