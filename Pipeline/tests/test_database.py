"""
Test dell'orchestratore del database (geoworld database): i profili, il
piano, quali stadi si fanno, gli argomenti passati ai comandi, la ripresa,
il manifest del database. Niente rete e niente GDAL: gli stadi veri si
sostituiscono con finti che ricordano come sono stati chiamati.
"""
import json
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from geoworld import cli, dbbuild, fetch, fetchosm  # noqa: E402

ITALY = dbbuild.PROFILES["italia"].bbox


def options_for(folder, profile="esempio", **extra):
    return dbbuild.Options(profile=dbbuild.PROFILES[profile], output=os.path.join(folder, "db"),
                           data=os.path.join(folder, "dati"), jobs=2, **extra)


class Profiles(unittest.TestCase):
    def test_profiles_are_sane(self):
        for name, profile in dbbuild.PROFILES.items():
            west, south, east, north = profile.bbox
            self.assertEqual(profile.name, name)
            self.assertLess(west, east, name)
            self.assertLess(south, north, name)
            self.assertTrue(ITALY[0] <= west and east <= ITALY[2] and ITALY[1] <= south and north <= ITALY[3],
                            f"{name} sta dentro l'Italia")
            self.assertIn(profile.osm_area, fetchosm.AREAS, name)

    def test_example_is_small_and_complete(self):
        example = dbbuild.PROFILES["esempio"]
        self.assertLess(dbbuild.bbox_area_km2(example.bbox), 1500.0, "l'esempio e' piccolo")
        self.assertTrue(example.sea, "l'esempio ha il mare: prova tutti gli strati")
        self.assertFalse(dbbuild.PROFILES["torino"].sea)

    def test_area(self):
        self.assertAlmostEqual(dbbuild.bbox_area_km2((0.0, 0.0, 1.0, 1.0)), 12364.0, delta=20.0)
        self.assertAlmostEqual(dbbuild.bbox_area_km2((12.0, 45.0, 13.0, 46.0)), 8640.0, delta=30.0)


class Stages(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.folder)

    def test_all_stages(self):
        self.assertEqual(dbbuild.stages_for(options_for(self.folder)), list(dbbuild.STAGES))
        self.assertEqual(dbbuild.stages_for(options_for(self.folder), "scarica"), list(dbbuild.DOWNLOAD_STAGES))
        self.assertEqual(dbbuild.stages_for(options_for(self.folder), "costruisci"), list(dbbuild.BUILD_STAGES))

    def test_sentinel_folder_per_year(self):
        first = options_for(self.folder)
        other = options_for(self.folder, year=2023)
        self.assertNotEqual(first.sentinel_dir(), other.sentinel_dir())

    def test_skips(self):
        stages = dbbuild.stages_for(options_for(self.folder, "torino"))
        self.assertNotIn("mare", stages, "Torino non ha il mare")
        stages = dbbuild.stages_for(options_for(self.folder, skip=("ortofoto",)))
        self.assertNotIn("immagini", stages)
        self.assertNotIn("ortofoto", stages)
        stages = dbbuild.stages_for(options_for(self.folder, skip=("strade", "acqua", "edifici")))
        self.assertNotIn("osm", stages, "senza strade, acqua ed edifici OSM non serve")
        self.assertNotIn("mare", stages)
        stages = dbbuild.stages_for(options_for(self.folder, skip=("vegetazione", "materiali")))
        self.assertNotIn("worldcover", stages)
        for always in ("dem", "terreno", "verifica", "manifest"):
            self.assertIn(always, stages)


class PlanTests(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.folder)

    def test_offline_plan(self):
        options = options_for(self.folder)
        plan = dbbuild.make_plan(options, online=False)
        what = " ".join(item[0] for item in plan.downloads)
        for expected in ("Copernicus", "OpenStreetMap", "mare", "WorldCover", "Sentinel-2"):
            self.assertIn(expected, what)
        self.assertGreater(plan.download_mb, 1000.0)
        self.assertGreater(plan.disk_mb, 0.0)
        self.assertEqual(set(plan.layers_mb), set(dbbuild.LAYERS))
        lines = []
        dbbuild.report_plan(options, plan, lines.append)
        self.assertTrue(any("totale" in line for line in lines))

    def test_present_files_are_not_downloaded(self):
        options = options_for(self.folder, "torino")
        os.makedirs(os.path.join(options.data, "osm"))
        with open(options.osm_file(), "wb") as handle:
            handle.write(b"x")
        for reference in fetch.tiles_for_bbox(30, options.bbox):
            os.makedirs(os.path.join(options.data, "copernicus"), exist_ok=True)
            with open(os.path.join(options.data, "copernicus", reference.filename), "wb") as handle:
                handle.write(b"x")
        plan = dbbuild.make_plan(options, online=False)
        present = {item[0].split(":")[0]: item[3] for item in plan.downloads}
        self.assertTrue(present["OpenStreetMap"])
        self.assertTrue(present["Copernicus DEM GLO-30"])
        self.assertNotIn("i poligoni del mare (osmdata.openstreetmap.de, il mondo intero)", present)

    def test_italy_imagery_uses_the_outline(self):
        plan = dbbuild.make_plan(options_for(self.folder, "italia"), online=False)
        sentinel = [item for item in plan.downloads if item[0].startswith("Sentinel-2")][0]
        self.assertIn("~90 quadrati", sentinel[0])

    def test_skipping_layers_lowers_the_plan(self):
        full = dbbuild.make_plan(options_for(self.folder), online=False)
        light = dbbuild.make_plan(options_for(self.folder, skip=("ortofoto",)), online=False)
        self.assertLess(light.download_mb, full.download_mb)
        self.assertNotIn("ortofoto", light.layers_mb)


class StageArguments(unittest.TestCase):
    """Gli argomenti che arrivano ai comandi veri (registrati invece di eseguiti)."""

    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.calls = []
        self.saved = dbbuild._run_cli
        dbbuild._run_cli = lambda argv, report: self.calls.append(list(argv))

    def tearDown(self):
        dbbuild._run_cli = self.saved
        shutil.rmtree(self.folder)

    def write_dem(self, options):
        os.makedirs(options.data_path("copernicus"), exist_ok=True)
        for reference in fetch.tiles_for_bbox(30, options.bbox):
            with open(options.data_path("copernicus", reference.filename), "wb") as handle:
                handle.write(b"x")

    def test_terrain_gets_only_the_area(self):
        options = options_for(self.folder)
        self.write_dem(options)
        # Un file di un'altra area nella stessa cartella condivisa non deve entrare.
        with open(options.data_path("copernicus", "Copernicus_DSM_COG_10_N45_00_E007_00_DEM.tif"), "wb") as handle:
            handle.write(b"x")
        dbbuild.stage_terrain(options, lambda _: None)
        argv = self.calls[0]
        self.assertEqual(argv[0], "build")
        inputs = argv[argv.index("-i") + 1:argv.index("-o")]
        self.assertEqual(len(inputs), len(fetch.tiles_for_bbox(30, options.bbox)))
        self.assertFalse(any("N45" in path for path in inputs))
        box = argv[argv.index("--bbox") + 1:argv.index("--bbox") + 5]
        self.assertEqual([float(value) for value in box], list(options.bbox))
        self.assertIn("--vertical-crs", argv)

    def test_terrain_with_your_dem(self):
        mine = os.path.join(self.folder, "tinitaly")
        os.makedirs(mine)
        for name in ("a.tif", "b.tif"):
            with open(os.path.join(mine, name), "wb") as handle:
                handle.write(b"x")
        options = options_for(self.folder, dem=[os.path.join(mine, "*.tif")], terrain_max_level=13)
        dbbuild.stage_terrain(options, lambda _: None)
        argv = self.calls[0]
        self.assertEqual(sum(1 for arg in argv if arg.endswith(".tif")), 2)
        self.assertEqual(argv[argv.index("--max-level") + 1], "13")

    def test_water_and_sea(self):
        options = options_for(self.folder)
        dbbuild.stage_water(options, lambda _: None)
        self.assertIn("--sea", self.calls[-1])
        dbbuild.stage_water(options_for(self.folder, "torino"), lambda _: None)
        self.assertNotIn("--sea", self.calls[-1], "Torino: niente mare")

    def test_materials_use_the_layers_that_exist(self):
        options = options_for(self.folder)
        dbbuild.stage_materials(options, lambda _: None)
        self.assertNotIn("--roads", self.calls[-1], "lo strato delle strade non c'e' ancora")
        for layer in ("strade", "acqua", "edifici"):
            os.makedirs(options.path(layer))
            with open(os.path.join(options.path(layer), "manifest.json"), "w") as handle:
                handle.write("{}")
        dbbuild.stage_materials(options, lambda _: None)
        argv = self.calls[-1]
        for flag in ("--roads", "--water", "--buildings", "--worldcover"):
            self.assertIn(flag, argv)
        self.assertEqual(argv[argv.index("--level") + 1], "14")

    def test_buildings_use_all_the_processors(self):
        options = options_for(self.folder)
        dbbuild.stage_buildings(options, lambda _: None)
        argv = self.calls[-1]
        self.assertEqual(argv[argv.index("--jobs") + 1], str(options.jobs), "i blocchi in parallelo")

    def test_imagery_input(self):
        options = options_for(self.folder)
        dbbuild.stage_imagery(options, lambda _: None)
        self.assertTrue(self.calls[-1][2].startswith("@") and self.calls[-1][2].endswith("ordine_scene.txt"))
        dbbuild.stage_imagery(options_for(self.folder, imagery_input=["D:/orto/*.tif"]), lambda _: None)
        self.assertEqual(self.calls[-1][2], "D:/orto/*.tif")

    def test_verify_every_layer(self):
        options = options_for(self.folder, skip=("edifici",))
        dbbuild.stage_verify(options, lambda _: None)
        commands = [argv[0] for argv in self.calls]
        self.assertIn("verify", commands)
        self.assertIn("verify-materials", commands)
        self.assertNotIn("verify-buildings", commands)


def create_downloads(options):
    """I file che la fase 'scarica' lascerebbe (vuoti: bastano per le impronte)."""
    def touch(path, content=b"x"):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as handle:
            handle.write(content)

    for reference in fetch.tiles_for_bbox(30, options.bbox):
        touch(options.data_path("copernicus", reference.filename))
    touch(options.osm_file())
    touch(options.sea_file())
    touch(options.data_path("worldcover", "ESA_WorldCover_10m_2021_v200_N39E012_Map.tif"))
    touch(os.path.join(options.sentinel_dir(), "ordine_scene.txt"), b"# ordine\nscena.tif\n")
    touch(os.path.join(options.sentinel_dir(), "scena.tif"))


class Run(unittest.TestCase):
    """Il comando intero, con gli stadi finti: fasi, ripresa, ricostruzione a cascata, cartella sbagliata, manifest."""

    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.calls = []
        self.saved = dict(dbbuild.STAGE_FUNCTIONS)
        self.fail_at = None

        def fake(name):
            def stage(options, report):
                self.calls.append(name)
                if name == self.fail_at:
                    raise dbbuild.StageFailed("finto")
                if name == "dem":
                    create_downloads(options)
                if name in dbbuild.LAYERS:
                    self.assertFalse(os.path.exists(os.path.join(options.path(name), "vecchio.bin")) and
                                     name in self.expect_clean, f"{name} doveva essere rifatto da capo")
                    os.makedirs(options.path(name), exist_ok=True)
                    kind = {"terreno": None}.get(name, name)
                    with open(os.path.join(options.path(name), "manifest.json"), "w", encoding="utf-8") as handle:
                        json.dump({"datasetKind": kind} if kind else {}, handle)
                    with open(os.path.join(options.path(name), "vecchio.bin"), "wb") as handle:
                        handle.write(b"\0" * 2048)
            return stage

        self.expect_clean = set()
        for name in dbbuild.STAGES:
            if name != "manifest":
                dbbuild.STAGE_FUNCTIONS[name] = fake(name)

    def tearDown(self):
        dbbuild.STAGE_FUNCTIONS.clear()
        dbbuild.STAGE_FUNCTIONS.update(self.saved)
        shutil.rmtree(self.folder)

    def run_db(self, options, **extra):
        return dbbuild.run(options, ignore_space=True, online_plan=False, report=lambda _: None, **extra)

    def test_dry_run_does_nothing(self):
        options = options_for(self.folder)
        self.assertEqual(self.run_db(options, dry_run=True), 0)
        self.assertEqual(self.calls, [])
        self.assertFalse(os.path.exists(options.path("stato.json")))

    def test_full_run_and_manifest(self):
        options = options_for(self.folder)
        self.assertEqual(self.run_db(options), 0)
        self.assertEqual(self.calls, [stage for stage in dbbuild.STAGES if stage != "manifest"])
        with open(options.path("database.json"), encoding="utf-8") as handle:
            document = json.load(handle)
        self.assertEqual(document["datasetKind"], "database")
        self.assertEqual(document["openOrder"], list(dbbuild.LAYERS))
        self.assertEqual(document["layers"]["materiali"]["kind"], "materiali")
        self.assertEqual(document["layers"]["terreno"]["kind"], "terrain")
        self.assertEqual(document["boundingBox"]["west"], options.bbox[0])
        with open(options.path("LEGGIMI.txt"), encoding="utf-8") as handle:
            self.assertIn("geo.Database.Open", handle.read())
        with open(options.path("ATTRIBUZIONI.txt"), encoding="utf-8") as handle:
            text = handle.read()
        self.assertIn("OpenStreetMap", text)
        self.assertIn("Copernicus", text)
        self.assertTrue(os.path.exists(options.path("log.txt")))

    def test_a_database_built_by_the_previous_version_is_not_rebuilt(self):
        options = options_for(self.folder)
        self.assertEqual(self.run_db(options), 0)
        # Lo stato.json com'era con la versione 1 delle impronte (le date dei file dentro).
        state = dbbuild.State(options.path("stato.json"))
        state.data.pop("fingerprintVersion")
        for stage in dbbuild.BUILD_STAGES:
            if state.inputs(stage):
                state.data["stages"][stage]["inputs"] = dbbuild.stage_inputs(options, stage, state, legacy=True)
        state.save()
        self.calls.clear()
        self.assertEqual(self.run_db(options, phase="costruisci"), 0)
        self.assertEqual(self.calls, ["verifica"], "niente da rifare: solo la verifica, che si fa sempre")

    def test_two_phases(self):
        options = options_for(self.folder)
        self.assertEqual(self.run_db(options, phase="scarica"), 0)
        self.assertEqual(self.calls, list(dbbuild.DOWNLOAD_STAGES))
        self.calls.clear()
        self.assertEqual(self.run_db(options, phase="costruisci"), 0)
        self.assertEqual(self.calls, [stage for stage in dbbuild.BUILD_STAGES if stage != "manifest"])
        self.calls.clear()
        self.assertEqual(self.run_db(options, phase="scarica"), 0, "la fase scarica si rifa' sempre (controlla gli aggiornamenti)")
        self.assertEqual(self.calls, list(dbbuild.DOWNLOAD_STAGES))
        self.calls.clear()
        self.run_db(options, phase="costruisci")
        self.assertEqual(self.calls, ["verifica"], "niente e' cambiato: si verifica e basta")

    def test_build_without_downloads(self):
        options = options_for(self.folder)
        self.assertEqual(self.run_db(options, phase="costruisci"), 1)
        self.assertEqual(self.calls, [], "senza i dati non si comincia nemmeno")

    def test_a_new_openstreetmap_rebuilds_what_uses_it(self):
        options = options_for(self.folder)
        self.run_db(options)
        self.calls.clear()
        with open(options.osm_file(), "wb") as handle:     # riscaricato: un'altra dimensione
            handle.write(b"nuovo OpenStreetMap")
        self.expect_clean = {"strade", "acqua", "edifici", "materiali"}
        self.assertEqual(self.run_db(options, phase="costruisci"), 0)
        self.assertEqual(self.calls, ["strade", "acqua", "edifici", "materiali", "verifica"],
                         "il terreno, le ortofoto e la vegetazione restano; i materiali si appoggiano sulle strade")

    def test_a_new_terrain_rebuilds_everything_on_it(self):
        options = options_for(self.folder)
        self.run_db(options)
        self.calls.clear()
        for path in options.dem_files():
            with open(path, "wb") as handle:
                handle.write(b"un DEM diverso")
        self.run_db(options, phase="costruisci")
        self.assertEqual(self.calls, ["terreno", "acqua", "vegetazione", "edifici", "materiali", "verifica"])

    def test_resume_after_a_failure(self):
        options = options_for(self.folder)
        self.fail_at = "acqua"
        self.assertEqual(self.run_db(options), 1)
        self.assertIn("acqua", self.calls)
        self.assertIn("vegetazione", self.calls, "chi non dipende dall'acqua va avanti lo stesso")
        self.assertIn("edifici", self.calls)
        self.assertNotIn("materiali", self.calls, "i materiali si appoggiano sull'acqua: aspettano")
        self.assertNotIn("verifica", self.calls)
        self.calls.clear()
        self.fail_at = None
        self.assertEqual(self.run_db(options, phase="costruisci"), 0)
        self.assertEqual(self.calls, ["acqua", "materiali", "verifica"], "si rifa' solo quello che manca")
        self.assertTrue(os.path.exists(os.path.join(options.path("acqua"), "vecchio.bin")),
                        "lo strato interrotto si riprende, non si cancella")

    def test_redo_and_only(self):
        options = options_for(self.folder)
        self.run_db(options)
        self.calls.clear()
        self.expect_clean = {"strade"}
        self.run_db(options, phase="costruisci", redo=("strade",), only=("strade", "materiali"))
        self.assertEqual(self.calls, ["strade", "materiali"], "strade rifatto da capo, e materiali che ci si appoggia")

    def test_other_database_in_the_folder(self):
        options = options_for(self.folder)
        self.run_db(options)
        other = dbbuild.Options(profile=dbbuild.PROFILES["torino"], output=options.output, data=options.data)
        self.assertEqual(self.run_db(other), 2)


class FakeProcess:
    """Uno stadio che finisce dopo qualche controllo, come un processo vero."""

    def __init__(self, test, stage, options):
        self.test, self.stage, self.polls = test, stage, 0
        test.started.append((stage, options.jobs, tuple(sorted(test.running))))
        test.running.add(stage)
        test.max_running = max(test.max_running, len(test.running))
        self.log_path = None

    def poll(self):
        self.polls += 1
        if self.polls < 3:
            return None
        self.test.running.discard(self.stage)
        if self.stage == "dem":
            create_downloads(self.test.options)
        if self.stage in dbbuild.LAYERS:
            os.makedirs(self.test.options.path(self.stage), exist_ok=True)
            with open(os.path.join(self.test.options.path(self.stage), "manifest.json"), "w") as handle:
                handle.write("{}")
        return 0


class Parallel(unittest.TestCase):
    """Lo scheduler: fino a N stadi insieme, le dipendenze rispettate, i processori divisi."""

    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.options = options_for(self.folder)
        self.options.jobs = 12
        self.started, self.running, self.max_running = [], set(), 0
        saved = dict(dbbuild.STAGE_FUNCTIONS)
        self.addCleanup(lambda: (dbbuild.STAGE_FUNCTIONS.clear(), dbbuild.STAGE_FUNCTIONS.update(saved)))
        dbbuild.STAGE_FUNCTIONS["manifest"] = lambda options, report: None

    def tearDown(self):
        shutil.rmtree(self.folder)

    def run_parallel(self, phase, parallel=3):
        launcher = lambda stage, options, report: FakeProcess(self, stage, options)  # noqa: E731
        return dbbuild.run(self.options, phase=phase, parallel=parallel, launcher=launcher, ignore_space=True,
                           online_plan=False, status_seconds=0.0, poll_seconds=0.001, report=lambda _: None)

    def test_downloads_together(self):
        self.assertEqual(self.run_parallel("scarica"), 0)
        self.assertEqual(self.max_running, 3, "tre scaricamenti insieme")
        self.assertEqual([stage for stage, _, _ in self.started], list(dbbuild.DOWNLOAD_STAGES))
        self.assertEqual(self.started[0][1], 4, "12 processori divisi fra i tre che partono insieme")

    def test_build_respects_dependencies(self):
        self.run_parallel("scarica")
        self.started.clear()
        self.assertEqual(self.run_parallel("costruisci"), 0)
        order = [stage for stage, _, _ in self.started]
        self.assertEqual(order[:3], ["terreno", "ortofoto", "strade"], "i tre che non aspettano nessuno partono insieme")
        when = {stage: running for stage, _, running in self.started}
        self.assertNotIn("terreno", when["acqua"] + when["vegetazione"] + when["edifici"],
                         "acqua, vegetazione, edifici partono solo dopo il terreno")
        for upstream in ("terreno", "acqua", "strade", "edifici"):
            self.assertNotIn(upstream, when["materiali"], f"i materiali aspettano {upstream}")
        self.assertEqual(when["verifica"], (), "la verifica parte quando tutti gli strati sono finiti")
        self.assertLessEqual(self.max_running, 3)

    def test_one_at_a_time(self):
        self.run_parallel("scarica", parallel=1)
        self.assertEqual(self.max_running, 1)
        self.assertEqual(self.started[0][1], 12, "da solo, tutti i processori")

    def test_options_travel_to_the_stage_process(self):
        back = dbbuild.options_from_json(dbbuild.options_to_json(self.options))
        self.assertEqual(back, self.options)
        self.assertIsInstance(back.profile.bbox, tuple)

    def test_stage_process_entry(self):
        calls = []
        dbbuild.STAGE_FUNCTIONS["strade"] = lambda options, report: calls.append(options.profile.name)
        path = os.path.join(self.folder, "opzioni.json")
        with open(path, "w", encoding="utf-8") as handle:
            handle.write(dbbuild.options_to_json(self.options))
        self.assertEqual(cli.main(["database", "--run-stage", "strade", "--options-file", path]), 0)
        self.assertEqual(calls, ["esempio"])

        def broken(options, report):
            raise dbbuild.StageFailed("rotto")

        dbbuild.STAGE_FUNCTIONS["strade"] = broken
        self.assertEqual(cli.main(["database", "--run-stage", "strade", "--options-file", path]), 1)


class Refresh(unittest.TestCase):
    """Riscaricare solo quello che e' cambiato sul server."""

    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.path = os.path.join(self.folder, "italy-latest.osm.pbf")
        self.downloads = 0
        self.remote = {"etag": "\"v1\"", "lastModified": "Tue, 03 Nov 2026 10:00:00 GMT", "length": "10"}

    def tearDown(self):
        shutil.rmtree(self.folder)

    def fetch(self, update=True, remote="same"):
        def headers(url):
            return None if remote is None else dict(self.remote)

        def download(url, path):
            self.downloads += 1
            with open(path, "wb") as handle:
                handle.write(b"0123456789")

        return dbbuild.refresh_download("https://esempio/italy-latest.osm.pbf", self.path, update=update,
                                        report=lambda _: None, headers=headers, download=download)

    def test_missing_then_same_then_changed(self):
        self.assertTrue(self.fetch())
        self.assertFalse(self.fetch(), "uguale sul server: non si riscarica")
        self.remote["etag"] = "\"v2\""
        self.assertTrue(self.fetch(), "cambiato sul server: si riscarica")
        self.assertEqual(self.downloads, 2)

    def test_first_download_into_a_new_folder(self):
        # La prima volta la cartella (dati\\mare) non esiste: si crea, prima di scriverci qualunque cosa.
        self.path = os.path.join(self.folder, "dati", "mare", "water-polygons-split-4326.zip")
        self.assertTrue(self.fetch())
        self.assertTrue(os.path.exists(self.path))
        self.assertTrue(os.path.exists(self.path + ".info.json"))
        self.assertFalse(os.path.exists(self.path + ".part.info.json"))

    def test_no_update_and_offline(self):
        self.fetch()
        self.remote["etag"] = "\"v2\""
        self.assertFalse(self.fetch(update=False), "--no-update: si tiene quello che c'e'")
        self.assertFalse(self.fetch(remote=None), "senza rete: si tiene quello che c'e'")
        self.assertEqual(self.downloads, 1)

    def test_file_without_record(self):
        with open(self.path, "wb") as handle:           # scaricato a mano, oggi: piu' nuovo del server
            handle.write(b"x")
        self.assertFalse(self.fetch())
        self.assertTrue(os.path.exists(self.path + ".info.json"), "ora si ricorda la versione")
        os.remove(self.path + ".info.json")
        os.utime(self.path, (0, 0))                       # del 1970: il server ha di meglio
        self.assertTrue(self.fetch())

    def test_stale_part_is_dropped(self):
        with open(self.path + ".part", "wb") as handle:
            handle.write(b"pezzo di una versione vecchia")
        with open(self.path + ".part.info.json", "w") as handle:
            json.dump({"etag": "\"v0\""}, handle)
        self.fetch()
        self.assertFalse(os.path.exists(self.path + ".part"))
        self.assertFalse(os.path.exists(self.path + ".part.info.json"))


class CommandLine(unittest.TestCase):
    def test_list_profiles(self):
        self.assertEqual(cli.main(["database", "--list-profiles"]), 0)

    def test_bbox_needs_osm_area(self):
        self.assertEqual(cli.main(["database", "--bbox", "12.4", "41.8", "12.6", "42.0", "--dry-run"]), 2)

    def test_unknown_profile(self):
        self.assertEqual(cli.main(["database", "atlantide", "--dry-run"]), 2)

    def test_custom_dry_run(self):
        folder = tempfile.mkdtemp()
        try:
            code = cli.main(["database", "roma", "--bbox", "12.4", "41.8", "12.6", "42.0", "--osm-area", "centro",
                             "-o", os.path.join(folder, "db"), "--data", os.path.join(folder, "dati"), "--dry-run"])
            self.assertEqual(code, 0)
        finally:
            shutil.rmtree(folder)


if __name__ == "__main__":
    unittest.main()
