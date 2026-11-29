"""
Test delle tre macchine (geoworld trasferisci, geoworld pacchetto-unreal): la
copia incrementale, cosa viaggia e cosa no, lo specchio dell'ambiente Python,
il kit di riserva, il pacchetto Unreal con DatabaseOnStart, e che un database
copiato (date nuove) non si ricostruisca. Niente rete, niente micromamba vero.
"""
import json
import os
import shutil
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))

from geoworld import cli, dbbuild, portable  # noqa: E402


def write(path, text="x", when=None):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text)
    if when is not None:
        os.utime(path, (when, when))
    return path


def tree(root):
    found = set()
    for directory, _, files in os.walk(root):
        for name in files:
            found.add(os.path.relpath(os.path.join(directory, name), root).replace("\\", "/"))
    return found


class Quiet:
    def __init__(self):
        self.lines = []

    def __call__(self, line):
        self.lines.append(line)

    def text(self):
        return "\n".join(self.lines)


class SyncTree(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.source = os.path.join(self.folder, "a")
        self.target = os.path.join(self.folder, "b")

    def tearDown(self):
        shutil.rmtree(self.folder, ignore_errors=True)

    def test_copies_then_only_what_changed(self):
        write(os.path.join(self.source, "uno.txt"), "1")
        write(os.path.join(self.source, "sotto", "due.txt"), "22")
        first = portable.sync_tree(self.source, self.target, report=Quiet())
        self.assertEqual((first["copied"], first["bytes"]), (2, 3))
        self.assertEqual(tree(self.target), {"uno.txt", "sotto/due.txt"})
        again = portable.sync_tree(self.source, self.target, report=Quiet())
        self.assertEqual((again["copied"], again["kept"]), (0, 2), "la seconda volta niente")
        write(os.path.join(self.source, "uno.txt"), "111", when=time.time() + 10)
        third = portable.sync_tree(self.source, self.target, report=Quiet())
        self.assertEqual((third["copied"], third["kept"]), (1, 1))
        with open(os.path.join(self.target, "uno.txt"), encoding="utf-8") as handle:
            self.assertEqual(handle.read(), "111")

    def test_same_size_newer_date_is_copied_and_fat32_rounding_is_not(self):
        now = time.time()
        write(os.path.join(self.source, "f.txt"), "aaaa", when=now)
        write(os.path.join(self.target, "f.txt"), "bbbb", when=now - 1.5)
        self.assertEqual(portable.sync_tree(self.source, self.target, report=Quiet())["copied"], 0,
                         "1,5 secondi: e' l'arrotondamento di FAT32, stesso file")
        os.utime(os.path.join(self.target, "f.txt"), (now - 60, now - 60))
        self.assertEqual(portable.sync_tree(self.source, self.target, report=Quiet())["copied"], 1)

    def test_different_size_within_the_tolerance_is_copied(self):
        now = time.time()
        write(os.path.join(self.source, "f.txt"), "lungo", when=now - 1)
        write(os.path.join(self.target, "f.txt"), "x", when=now)
        self.assertEqual(portable.sync_tree(self.source, self.target, report=Quiet())["copied"], 1,
                         "1 secondo e' FAT32, non 'piu' nuovo': conta la dimensione diversa")

    def test_newer_file_in_target_is_left_and_counted(self):
        now = time.time()
        write(os.path.join(self.source, "f.txt"), "vecchio", when=now - 100)
        write(os.path.join(self.target, "f.txt"), "nuovissimo", when=now)
        result = portable.sync_tree(self.source, self.target, report=Quiet())
        self.assertEqual((result["copied"], result["newer_there"]), (0, 1))
        with open(os.path.join(self.target, "f.txt"), encoding="utf-8") as handle:
            self.assertEqual(handle.read(), "nuovissimo", "la direzione sbagliata non cancella il lavoro")

    def test_never_deletes_without_mirror(self):
        write(os.path.join(self.source, "a.txt"))
        write(os.path.join(self.target, "solo_di_la.txt"))
        portable.sync_tree(self.source, self.target, report=Quiet())
        self.assertIn("solo_di_la.txt", tree(self.target))

    def test_mirror_removes_extra_files_and_copies_older(self):
        now = time.time()
        write(os.path.join(self.source, "Lib", "pacchetto", "nuovo.py"), "n", when=now - 100)
        write(os.path.join(self.target, "Lib", "pacchetto", "nuovo.py"), "piu' nuovo di la'", when=now)
        write(os.path.join(self.target, "Lib", "vecchio", "vecchio.py"), "v")
        write(os.path.join(self.target, "Lib", "salta", "tieni.py"), "t")
        result = portable.sync_tree(self.source, self.target, mirror=True, skip_dirs={"salta"}, report=Quiet())
        self.assertEqual(result["removed"], 1)
        self.assertEqual(result["copied"], 1, "nello specchio conta l'origine, anche se piu' vecchia")
        self.assertEqual(tree(self.target), {"Lib/pacchetto/nuovo.py", "Lib/salta/tieni.py"})
        self.assertFalse(os.path.exists(os.path.join(self.target, "Lib", "vecchio")), "cartella vuota tolta")

    def test_skips(self):
        write(os.path.join(self.source, "tieni.txt"))
        write(os.path.join(self.source, "mezzo.zip.part"))
        write(os.path.join(self.source, "mezzo.zip.part.info.json"))
        write(os.path.join(self.source, "x", "__pycache__", "m.pyc"))
        write(os.path.join(self.source, "x", "log_strade.txt"))
        write(os.path.join(self.source, "x", "salta", "dentro.txt"))
        write(os.path.join(self.source, "y", "salta", "resta.txt"))
        portable.sync_tree(self.source, self.target, skip_dirs={"__pycache__"}, skip_paths=("x/salta",),
                           skip_files=("log*.txt",), report=Quiet())
        self.assertEqual(tree(self.target), {"tieni.txt", "y/salta/resta.txt"})

    def test_dry_run_counts_without_copying(self):
        write(os.path.join(self.source, "a.txt"), "12345")
        result = portable.sync_tree(self.source, self.target, dry_run=True, report=Quiet())
        self.assertEqual((result["copied"], result["bytes"]), (1, 5))
        self.assertFalse(os.path.exists(self.target))

    def test_missing_source_is_nothing(self):
        self.assertEqual(portable.sync_tree(os.path.join(self.folder, "non_c_e"), self.target,
                                            report=Quiet())["copied"], 0)


class FakeMamba:
    """Risponde a "env export --explicit" con l'elenco dei pacchetti dati."""

    def __init__(self, names, md5_works=True):
        self.names = names
        self.md5_works = md5_works
        self.calls = []

    def __call__(self, arguments):
        self.calls.append(arguments)

        class Result:
            pass

        result = Result()
        if "--md5" in arguments and not self.md5_works:
            result.returncode, result.stdout = 2, ""
            return result
        lines = ["# platform: win-64", "@EXPLICIT"]
        lines += [f"https://conda.anaconda.org/conda-forge/win-64/{name}#abc" for name in self.names]
        result.returncode, result.stdout = 0, "\n".join(lines) + "\n"
        return result


def make_repository(root, with_environment=True, with_cache=True):
    """Una cartella di GeoWorld in piccolo."""
    write(os.path.join(root, "TestNewIG.uproject"), "{}")
    write(os.path.join(root, "Config", "DefaultGame.ini"),
          "[/Script/EngineSettings.GeneralProjectSettings]\nProjectID=1\n\n"
          "[/Script/GeoCore.GeoWorldSettings]\nOriginLatitude=40.8\n\n[/Script/Altro]\nX=1\n")
    write(os.path.join(root, "Source", "TestNewIG", "TestNewIG.cpp"), "//")
    write(os.path.join(root, "Plugins", "GeoWorld", "Source", "a.cpp"), "//")
    write(os.path.join(root, "Plugins", "GeoWorld", "Binaries", "Win64", "UnrealEditor-GeoCore.dll"), "dll")
    write(os.path.join(root, "Plugins", "GeoWorld", "Intermediate", "x.obj"), "obj")
    write(os.path.join(root, "Binaries", "Win64", "UnrealEditor-TestNewIG.dll"), "dll")
    write(os.path.join(root, "Saved", "Logs", "log.txt"), "log")
    write(os.path.join(root, ".git", "HEAD"), "ref")
    write(os.path.join(root, "docs", "x.md"), "#")
    pipeline = os.path.join(root, "Pipeline")
    write(os.path.join(pipeline, "run.py"), "#")
    write(os.path.join(pipeline, "geoworld", "cli.py"), "#")
    write(os.path.join(pipeline, "geoworld", "__pycache__", "cli.pyc"), "pyc")
    write(os.path.join(pipeline, "dati", "osm", "sud-latest.osm.pbf"), "pbf")
    write(os.path.join(pipeline, "dati", "osm", "sud-latest.osm.pbf.info.json"), "{}")
    write(os.path.join(pipeline, "dati", "mare", "water.zip.part"), "mezzo")
    write(os.path.join(pipeline, "dataset", "esempio", "database.json"), json.dumps({"datasetKind": "database"}))
    write(os.path.join(pipeline, "dataset", "esempio", "stato.json"), "{}")
    write(os.path.join(pipeline, "dataset", "esempio", "log.txt"), "log")
    write(os.path.join(pipeline, "dataset", "esempio", "log_terreno.txt"), "log")
    write(os.path.join(pipeline, "dataset", "esempio", "terreno", "dataset.json"), "{}")
    write(os.path.join(pipeline, "dataset", "esempio", "terreno", "_work", "grande.tif"), "intermedio")
    write(os.path.join(pipeline, "dataset", "esempio", "_stadi", "terreno.json"), "{}")
    if with_environment:
        tools = os.path.join(pipeline, "ambiente")
        write(os.path.join(tools, "micromamba.exe"), "mamba")
        write(os.path.join(tools, "env", "python.exe"), "python")
        write(os.path.join(tools, "env", "geoworld-environment.yml"), "name: geoworld")
        write(os.path.join(tools, "env", "Lib", "__pycache__", "os.pyc"), "pyc")
        if with_cache:
            write(os.path.join(tools, "radice", "pkgs", "numpy-1.0-0.conda"), "numpy")
            write(os.path.join(tools, "radice", "pkgs", "gdal-3.9-0.conda"), "gdal")
            write(os.path.join(tools, "radice", "pkgs", "vecchio-0.1-0.conda"), "vecchio")
            write(os.path.join(tools, "radice", "pkgs", "numpy-1.0-0", "info", "index.json"), "{}")


class Transfer(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.repo = os.path.join(self.folder, "TestNewIG")
        self.usb = os.path.join(self.folder, "chiavetta", "GeoWorld")
        make_repository(self.repo)
        self.mamba = FakeMamba(["numpy-1.0-0.conda", "gdal-3.9-0.conda"])

    def tearDown(self):
        shutil.rmtree(self.folder, ignore_errors=True)

    def transfer(self, origin, destination, **extra):
        report = Quiet()
        extra.setdefault("runner", self.mamba)
        results = portable.transfer(origin, destination, report=report, ignore_space=True, **extra)
        return results, report

    def test_what_travels(self):
        self.transfer(self.repo, self.usb)
        files = tree(self.usb)
        for expected in ["TestNewIG.uproject", "Config/DefaultGame.ini", "Source/TestNewIG/TestNewIG.cpp",
                         "Plugins/GeoWorld/Source/a.cpp", "docs/x.md", "Pipeline/run.py", "Pipeline/geoworld/cli.py",
                         "Pipeline/dati/osm/sud-latest.osm.pbf", "Pipeline/dati/osm/sud-latest.osm.pbf.info.json",
                         "Pipeline/ambiente/micromamba.exe", "Pipeline/ambiente/env/python.exe",
                         "Pipeline/ambiente/env/geoworld-environment.yml",
                         "Pipeline/ambiente/env/Lib/__pycache__/os.pyc",
                         "Pipeline/kit/geoworld-explicit.txt", "Pipeline/kit/micromamba.exe",
                         "Pipeline/kit/geoworld-environment.yml",
                         "Pipeline/kit/pkgs/numpy-1.0-0.conda", "Pipeline/kit/pkgs/gdal-3.9-0.conda",
                         "GEOWORLD-LEGGIMI.txt"]:
            self.assertIn(expected, files)
        for path in files:
            self.assertFalse(path.startswith((".git/", "Saved/", "Binaries/", "Pipeline/dataset/",
                                              "Pipeline/ambiente/radice/")), path)
            self.assertNotIn("Intermediate", path)
            self.assertNotIn("/Binaries/", path)
            self.assertFalse(path.endswith(".part"), path)
            self.assertFalse(path.startswith("Pipeline/geoworld/__pycache__"), path)
        self.assertNotIn("Pipeline/kit/pkgs/vecchio-0.1-0.conda", files, "solo i pacchetti dell'ambiente")
        with open(os.path.join(self.usb, "Pipeline", "kit", "geoworld-explicit.txt"), encoding="utf-8") as handle:
            self.assertIn("@EXPLICIT", handle.read())
        self.assertIn("--md5", self.mamba.calls[0])

    def test_second_time_copies_nothing_then_only_the_new_download(self):
        self.transfer(self.repo, self.usb)
        results, _ = self.transfer(self.repo, self.usb)
        self.assertEqual(sum(item["copied"] for item in results.values()), 0)
        write(os.path.join(self.repo, "Pipeline", "dati", "osm", "sud-latest.osm.pbf"), "pbf nuovo",
              when=time.time() + 10)
        results, _ = self.transfer(self.repo, self.usb)
        self.assertEqual(results["dati scaricati"]["copied"], 1)
        self.assertEqual(sum(item["copied"] for item in results.values()), 1)

    def test_from_usb_to_the_offline_machine(self):
        self.transfer(self.repo, self.usb)
        machine = os.path.join(self.folder, "D", "GeoWorld")
        results, report = self.transfer(self.usb, machine, runner=lambda arguments: self.fail("niente micromamba"))
        files = tree(machine)
        self.assertIn("Pipeline/ambiente/env/python.exe", files)
        self.assertIn("Pipeline/kit/pkgs/gdal-3.9-0.conda", files, "il kit arriva com'e'")
        self.assertIn("Pipeline/dati/osm/sud-latest.osm.pbf", files)
        self.assertIn("kit di riserva", results)
        leaflet = os.path.join(self.usb, "GEOWORLD-LEGGIMI.txt")
        os.utime(leaflet, (time.time() - 100, time.time() - 100))
        results, report = self.transfer(self.usb, machine, runner=lambda arguments: self.fail("niente micromamba"))
        self.assertEqual(results["progetto (codice, Unreal)"]["copied"], 0, "la seconda volta niente")
        self.assertNotIn("PIU' NUOVI", report.text(), "il foglio LEGGIMI di ogni copia e' suo")
        with open(os.path.join(machine, "GEOWORLD-LEGGIMI.txt"), encoding="utf-8") as handle:
            self.assertIn(self.usb, handle.read(), "dice da dove viene")

    def test_environment_is_mirrored(self):
        self.transfer(self.repo, self.usb)
        stale = os.path.join(self.usb, "Pipeline", "ambiente", "env", "Lib", "numpy-1.0.dist-info", "METADATA")
        write(stale)
        extra_data = write(os.path.join(self.usb, "Pipeline", "dati", "mio.txt"))
        results, _ = self.transfer(self.repo, self.usb)
        self.assertFalse(os.path.exists(stale), "la versione vecchia di un pacchetto non resta")
        self.assertEqual(results["ambiente Python"]["removed"], 1)
        self.assertTrue(os.path.exists(extra_data), "i dati non si cancellano mai")

    def test_options(self):
        self.transfer(self.repo, self.usb, include_data=False, databases=("esempio", "manca"), with_binaries=True,
                      with_kit=False)
        files = tree(self.usb)
        self.assertFalse(any(path.startswith("Pipeline/dati/") for path in files))
        self.assertFalse(any(path.startswith("Pipeline/kit/") for path in files))
        self.assertIn("Binaries/Win64/UnrealEditor-TestNewIG.dll", files)
        self.assertIn("Plugins/GeoWorld/Binaries/Win64/UnrealEditor-GeoCore.dll", files)
        self.assertIn("Pipeline/dataset/esempio/database.json", files)
        self.assertNotIn("Pipeline/dataset/esempio/terreno/_work/grande.tif", files, "niente intermedi")
        self.assertNotIn("Pipeline/dataset/esempio/_stadi/terreno.json", files)

    def test_kit_without_md5_and_without_cache(self):
        self.mamba.md5_works = False
        self.transfer(self.repo, self.usb)
        self.assertIn("Pipeline/kit/geoworld-explicit.txt", tree(self.usb))
        self.assertEqual(len(self.mamba.calls), 2, "senza --md5 la seconda volta")
        other = os.path.join(self.folder, "senza_cache")
        make_repository(other, with_cache=False)
        self.transfer(other, os.path.join(self.folder, "u2"))
        self.assertNotIn("Pipeline/kit/geoworld-explicit.txt", tree(os.path.join(self.folder, "u2")))

    def test_broken_mamba_is_only_a_warning(self):
        broken = lambda arguments: type("Result", (), {"returncode": 1, "stdout": ""})()  # noqa: E731
        _, report = self.transfer(self.repo, self.usb, runner=broken)
        self.assertIn("kit di riserva: micromamba non ha dato", report.text())
        self.assertNotIn("Pipeline/kit/geoworld-explicit.txt", tree(self.usb))
        self.assertIn("Pipeline/ambiente/env/python.exe", tree(self.usb))

    def test_missing_packages_are_reported(self):
        self.mamba.names.append("proj-9-0.conda")
        _, report = self.transfer(self.repo, self.usb)
        self.assertIn("1 pacchetti non sono nella cache", report.text())

    def test_refuses_nested_destinations(self):
        with self.assertRaises(portable.TransferError):
            self.transfer(self.repo, os.path.join(self.repo, "copia"))
        with self.assertRaises(portable.TransferError):
            self.transfer(self.repo, self.folder)
        with self.assertRaises(portable.TransferError):
            self.transfer(self.repo, self.repo)

    def test_refuses_a_folder_that_is_not_geoworld(self):
        with self.assertRaises(portable.TransferError):
            self.transfer(os.path.join(self.folder, "chiavetta"), os.path.join(self.folder, "altro"))

    def test_space_check(self):
        original = portable._free_bytes
        portable._free_bytes = lambda path: 3
        try:
            with self.assertRaises(portable.TransferError) as caught:
                portable.transfer(self.repo, self.usb, report=Quiet(), runner=self.mamba)
            self.assertIn("liberi", str(caught.exception))
            self.assertFalse(os.path.exists(os.path.join(self.usb, "TestNewIG.uproject")), "niente a meta'")
            portable.transfer(self.repo, self.usb, report=Quiet(), runner=self.mamba, ignore_space=True)
            portable.transfer(self.repo, os.path.join(self.folder, "prova"), report=Quiet(), runner=self.mamba,
                              dry_run=True)
            self.assertFalse(os.path.exists(os.path.join(self.folder, "prova")), "la prova non copia")
        finally:
            portable._free_bytes = original

    def test_fat32_message(self):
        original = portable.shutil.copy2

        def failing(source, target):
            raise OSError(27, "File too large")

        portable.shutil.copy2 = failing
        try:
            with self.assertRaises(portable.TransferError) as caught:
                portable._copy(os.path.join(self.repo, "TestNewIG.uproject"), os.path.join(self.usb, "x"),
                               portable.FAT32_LIMIT + 1)
            self.assertIn("FAT32", str(caught.exception))
            with self.assertRaises(portable.TransferError) as caught:
                portable._copy(os.path.join(self.repo, "TestNewIG.uproject"), os.path.join(self.usb, "x"), 10)
            self.assertNotIn("FAT32", str(caught.exception))
        finally:
            portable.shutil.copy2 = original


class UnrealPackage(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.repo = os.path.join(self.folder, "TestNewIG")
        self.package = os.path.join(self.folder, "F", "GeoWorld-Unreal")
        make_repository(self.repo)

    def tearDown(self):
        shutil.rmtree(self.folder, ignore_errors=True)

    def settings(self):
        with open(os.path.join(self.package, "Config", "DefaultGame.ini"), encoding="utf-8") as handle:
            return handle.read()

    def test_layout_and_database_on_start(self):
        portable.package_unreal(self.repo, "esempio", self.package, report=Quiet(), ignore_space=True)
        files = tree(self.package)
        for expected in ["TestNewIG.uproject", "Source/TestNewIG/TestNewIG.cpp", "Plugins/GeoWorld/Source/a.cpp",
                         "Binaries/Win64/UnrealEditor-TestNewIG.dll",
                         "Plugins/GeoWorld/Binaries/Win64/UnrealEditor-GeoCore.dll",
                         "Database/esempio/database.json", "Database/esempio/terreno/dataset.json",
                         "GEOWORLD-LEGGIMI.txt"]:
            self.assertIn(expected, files)
        for path in files:
            self.assertFalse(path.startswith(("Pipeline/", "Saved/", ".git/")), path)
            self.assertNotIn("_work", path)
            self.assertNotIn("_stadi", path)
            self.assertNotIn("log", os.path.basename(path).lower().replace("leggimi", ""))
        self.assertNotIn("Database/esempio/stato.json", files)
        text = self.settings()
        self.assertIn("DatabaseOnStart=Database/esempio", text)
        section = text.split("[/Script/GeoCore.GeoWorldSettings]")[1].split("[/Script/Altro]")[0]
        self.assertIn("OriginLatitude=40.8", section)
        self.assertIn("DatabaseOnStart=Database/esempio", section, "nella sezione del plugin")
        self.assertIn("ProjectID=1", text, "il resto resta")
        with open(os.path.join(self.repo, "Config", "DefaultGame.ini"), encoding="utf-8") as handle:
            self.assertNotIn("DatabaseOnStart", handle.read(), "il progetto originale non si tocca")

    def test_again_with_another_profile_and_without_binaries(self):
        portable.package_unreal(self.repo, "esempio", self.package, report=Quiet(), ignore_space=True)
        write(os.path.join(self.repo, "Pipeline", "dataset", "torino", "database.json"), "{}")
        settings = os.path.join(self.repo, "Config", "DefaultGame.ini")
        os.utime(settings, (time.time() - 100, time.time() - 100))
        report = Quiet()
        portable.package_unreal(self.repo, "torino", os.path.join(self.folder, "G"), with_binaries=False,
                                report=report, ignore_space=True)
        self.assertNotIn("Binaries/Win64/UnrealEditor-TestNewIG.dll", tree(os.path.join(self.folder, "G")))
        report = Quiet()
        portable.package_unreal(self.repo, "torino", self.package, report=report, ignore_space=True)
        self.assertEqual(self.settings().count("DatabaseOnStart="), 1, "sostituito, non aggiunto")
        self.assertIn("DatabaseOnStart=Database/torino", self.settings())
        self.assertNotIn("PIU' NUOVI", report.text(), "DefaultGame.ini si rifa' ogni volta")

    def test_unbuilt_database_is_refused(self):
        with self.assertRaises(portable.TransferError):
            portable.package_unreal(self.repo, "torino", self.package, report=Quiet())

    def test_with_pipeline(self):
        portable.package_unreal(self.repo, "esempio", self.package, with_pipeline=True, report=Quiet(),
                                ignore_space=True)
        files = tree(self.package)
        self.assertIn("Pipeline/run.py", files)
        self.assertFalse(any(path.startswith(("Pipeline/dati/", "Pipeline/ambiente/", "Pipeline/dataset/"))
                             for path in files))


class DatabaseOnStartIni(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.ini = os.path.join(self.folder, "DefaultGame.ini")

    def tearDown(self):
        shutil.rmtree(self.folder, ignore_errors=True)

    def result(self, text):
        if text is not None:
            write(self.ini, text)
        portable.set_database_on_start(self.ini, "Database/esempio")
        with open(self.ini, encoding="utf-8") as handle:
            return handle.read()

    def test_new_file(self):
        self.assertEqual(self.result(None), "[/Script/GeoCore.GeoWorldSettings]\nDatabaseOnStart=Database/esempio\n")

    def test_section_missing(self):
        self.assertEqual(self.result("[A]\nX=1\n"),
                         "[A]\nX=1\n\n[/Script/GeoCore.GeoWorldSettings]\nDatabaseOnStart=Database/esempio\n")

    def test_section_last(self):
        self.assertEqual(self.result("[/Script/GeoCore.GeoWorldSettings]\nA=1\n\n"),
                         "[/Script/GeoCore.GeoWorldSettings]\nA=1\nDatabaseOnStart=Database/esempio\n")

    def test_section_in_the_middle_keeps_the_blank_line(self):
        self.assertEqual(self.result("[/Script/GeoCore.GeoWorldSettings]\nA=1\n\n[B]\nY=2\n"),
                         "[/Script/GeoCore.GeoWorldSettings]\nA=1\nDatabaseOnStart=Database/esempio\n\n[B]\nY=2\n")

    def test_replaces_existing_value(self):
        self.assertEqual(self.result("[/Script/GeoCore.GeoWorldSettings]\nDatabaseOnStart=C:/vecchio\nA=1\n"),
                         "[/Script/GeoCore.GeoWorldSettings]\nDatabaseOnStart=Database/esempio\nA=1\n")

    def test_other_sections_with_the_same_key_are_left(self):
        text = self.result("[Altro]\nDatabaseOnStart=resta\n")
        self.assertIn("[Altro]\nDatabaseOnStart=resta\n", text)
        self.assertEqual(text.count("DatabaseOnStart="), 2)


class CopiedDatabaseIsNotRebuilt(unittest.TestCase):
    """Copiati per chiavetta, i file hanno date nuove: l'impronta dei dati scaricati non le guarda."""

    def setUp(self):
        self.folder = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.folder, ignore_errors=True)

    def test_downloaded_files_ignore_the_date_but_not_the_version(self):
        path = write(os.path.join(self.folder, "osm", "sud.osm.pbf"), "pbf")
        write(path + ".info.json", json.dumps({"etag": "\"v1\""}))
        before = dbbuild._files_stamp([path])
        os.utime(path, (time.time() + 3600, time.time() + 3600))
        self.assertEqual(dbbuild._files_stamp([path]), before, "la data nuova della copia non conta")
        write(path + ".info.json", json.dumps({"etag": "\"v2\""}))
        self.assertNotEqual(dbbuild._files_stamp([path]), before, "una versione nuova del server si'")

    def make_database(self):
        """Un database 'esempio' costruito con la versione 1 delle impronte (le date dentro)."""
        options = dbbuild.Options(profile=dbbuild.PROFILES["esempio"], output=os.path.join(self.folder, "db"),
                                  data=os.path.join(self.folder, "dati"), jobs=1)
        for reference in dbbuild.fetch_dem.tiles_for_bbox(30, options.bbox):
            write(options.data_path("copernicus", reference.filename), "dem")
        write(options.osm_file(), "pbf")
        write(options.osm_file() + ".info.json", json.dumps({"etag": "\"osm1\""}))
        write(options.sea_file(), "mare")
        for name in options.worldcover_names():
            write(options.data_path("worldcover", dbbuild._worldcover_file(name)), "wc")
        write(os.path.join(options.sentinel_dir(), dbbuild.fetchimagery.ORDER_FILENAME), "scena.tif\n")
        write(os.path.join(options.sentinel_dir(), "scena.tif"), "tci")
        state = dbbuild.State(options.path("stato.json"))
        state.data.pop("fingerprintVersion")          # come uno stato.json di prima
        for stage in dbbuild.BUILD_STAGES:
            inputs = dbbuild.stage_inputs(options, stage, state, legacy=True)
            if inputs:
                state.start(stage, inputs)
                state.mark(stage, 1.0)
        return options, state

    def prepare_all(self, options):
        state = dbbuild.State(options.path("stato.json"))
        dbbuild.migrate_fingerprints(options, state, lambda _: None)
        return {stage: dbbuild.prepare_stage(options, stage, state, (), lambda _: None)
                for stage in dbbuild.BUILD_STAGES if dbbuild.stage_inputs(options, stage, state)}

    def test_old_fingerprints_are_migrated_without_rebuilding(self):
        options, _ = self.make_database()
        state = dbbuild.State(options.path("stato.json"))
        self.assertEqual(dbbuild.migrate_fingerprints(options, state, lambda _: None), 7)
        self.assertEqual(dbbuild.State(options.path("stato.json")).data["fingerprintVersion"], 2)
        self.assertEqual(dbbuild.migrate_fingerprints(options, state, lambda _: None), 0, "una volta sola")
        actions = self.prepare_all(options)
        self.assertEqual(set(actions.values()), {"skip"}, actions)
        # E poi la copia per chiavetta (date nuove) non cambia niente.
        for directory, _, files in os.walk(options.data):
            for name in files:
                os.utime(os.path.join(directory, name), (time.time() + 7200, time.time() + 7200))
        self.assertEqual(set(self.prepare_all(options).values()), {"skip"})

    def test_a_really_changed_file_still_rebuilds_with_its_cascade(self):
        options, _ = self.make_database()
        write(options.osm_file(), "pbf piu' lungo", when=time.time() + 100)   # riscaricato, poi la migrazione
        actions = self.prepare_all(options)
        for stage in ("strade", "acqua", "edifici", "materiali"):
            self.assertEqual(actions[stage], "run", stage)
        for stage in ("terreno", "ortofoto", "vegetazione"):
            self.assertEqual(actions[stage], "skip", stage)

    def test_the_legacy_fingerprint_is_exactly_the_old_one(self):
        """Quello che scriveva la versione 1: [nome, dimensione, data] per ogni file. Deve restare cosi'."""
        options, state = self.make_database()
        info = os.stat(options.osm_file())
        expected = json.dumps([list(options.bbox), [[os.path.basename(options.osm_file()), info.st_size,
                                                     int(info.st_mtime)]]], sort_keys=True)
        self.assertEqual(dbbuild.stage_inputs(options, "strade", state, legacy=True), expected)
        self.assertNotEqual(dbbuild.stage_inputs(options, "strade", state), expected)

    def test_own_imagery_keeps_the_date(self):
        own = write(os.path.join(self.folder, "mie_ortofoto", "a.tif"), "tif")
        options = dbbuild.Options(profile=dbbuild.PROFILES["esempio"], output=os.path.join(self.folder, "db"),
                                  data=os.path.join(self.folder, "dati"), jobs=1,
                                  imagery_input=[os.path.join(self.folder, "mie_ortofoto", "*.tif")])
        state = dbbuild.State(options.path("stato.json"))
        before = dbbuild.stage_inputs(options, "ortofoto", state)
        os.utime(own, (time.time() + 3600, time.time() + 3600))
        self.assertNotEqual(dbbuild.stage_inputs(options, "ortofoto", state), before,
                            "un'ortofoto tua sostituita con una della stessa misura si vede dalla data")

    def test_new_databases_start_in_the_new_format(self):
        state = dbbuild.State(os.path.join(self.folder, "nuovo", "stato.json"))
        self.assertEqual(state.data["fingerprintVersion"], dbbuild.FINGERPRINT_VERSION)

    def test_own_files_keep_the_date(self):
        path = write(os.path.join(self.folder, "mio.tif"), "tif")
        before = dbbuild._files_stamp([path], with_dates=True)
        os.utime(path, (time.time() + 3600, time.time() + 3600))
        self.assertNotEqual(dbbuild._files_stamp([path], with_dates=True), before)


class Commands(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.repo = os.path.join(self.folder, "TestNewIG")
        make_repository(self.repo, with_environment=False)
        self.original = cli.REPO_ROOT
        cli.REPO_ROOT = self.repo

    def tearDown(self):
        cli.REPO_ROOT = self.original
        shutil.rmtree(self.folder, ignore_errors=True)

    def test_repo_root_is_the_project(self):
        self.assertTrue(os.path.exists(os.path.join(self.original, "TestNewIG.uproject")))

    def test_transfer_and_package_commands(self):
        usb = os.path.join(self.folder, "usb")
        self.assertEqual(cli.main(["trasferisci", usb, "--ignore-space"]), 0)
        self.assertTrue(os.path.exists(os.path.join(usb, "Pipeline", "run.py")))
        self.assertEqual(cli.main(["trasferisci", os.path.join(self.repo, "dentro")]), 1)
        package = os.path.join(self.folder, "pkg")
        self.assertEqual(cli.main(["pacchetto-unreal", "esempio", package, "--no-binaries", "--ignore-space"]), 0)
        self.assertFalse(os.path.exists(os.path.join(package, "Binaries")))
        self.assertTrue(os.path.exists(os.path.join(package, "Database", "esempio", "database.json")))
        self.assertEqual(cli.main(["pacchetto-unreal", "manca", package]), 1)
        self.assertEqual(cli.main(["trasferisci", os.path.join(self.folder, "prova"), "--dry-run"]), 0)
        self.assertFalse(os.path.exists(os.path.join(self.folder, "prova")))


class OfflineBuild(unittest.TestCase):
    """La macchina che costruisce non ha internet: costruire non chiede niente ai server."""

    def test_build_phase_plans_offline(self):
        seen = {}
        original = dbbuild.run

        def fake_run(options, **extra):
            seen[extra["phase"]] = extra["online_plan"]
            return 0

        dbbuild.run = fake_run
        folder = tempfile.mkdtemp()
        try:
            for phase in ("costruisci", "scarica", "tutto"):
                self.assertEqual(cli.main(["database", "esempio", "-o", os.path.join(folder, "db"), "--data",
                                           os.path.join(folder, "dati"), "--phase", phase]), 0)
        finally:
            dbbuild.run = original
            shutil.rmtree(folder, ignore_errors=True)
        self.assertEqual(seen, {"costruisci": False, "scarica": True, "tutto": True})

    def test_no_build_stage_downloads(self):
        calls = []
        originals = (dbbuild.fetchosm.download, dbbuild.fetchimagery.fetch, dbbuild.urllib.request.urlopen)

        def forbidden(*arguments, **extra):
            calls.append(arguments)
            raise AssertionError("la rete, costruendo")

        dbbuild.fetchosm.download = dbbuild.fetchimagery.fetch = dbbuild.urllib.request.urlopen = forbidden
        original_cli = dbbuild._run_cli
        dbbuild._run_cli = lambda argv, report: None
        folder = tempfile.mkdtemp()
        try:
            options = dbbuild.Options(profile=dbbuild.PROFILES["esempio"], output=os.path.join(folder, "db"),
                                      data=os.path.join(folder, "dati"), jobs=1)
            write(os.path.join(options.data_path("copernicus"), "x.tif"))
            original_dem = dbbuild.Options.dem_files
            dbbuild.Options.dem_files = lambda self: [os.path.join(self.data_path("copernicus"), "x.tif")]
            try:
                for stage in dbbuild.BUILD_STAGES:
                    try:
                        dbbuild.STAGE_FUNCTIONS[stage](options, lambda _: None)
                    except (dbbuild.StageFailed, OSError, ValueError, KeyError):
                        pass   # mancano i dati veri: va bene, basta che non si vada in rete
            finally:
                dbbuild.Options.dem_files = original_dem
        finally:
            dbbuild.fetchosm.download, dbbuild.fetchimagery.fetch, dbbuild.urllib.request.urlopen = originals
            dbbuild._run_cli = original_cli
            shutil.rmtree(folder, ignore_errors=True)
        self.assertEqual(calls, [])


if __name__ == "__main__":
    unittest.main()
