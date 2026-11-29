"""
Tre macchine: chi scarica (online), chi costruisce (offline, potente), chi
mostra (Unreal). Fra l'una e l'altra una chiavetta.

    1. SCARICA (online)       scarica-database.bat, poi
                                  trasferisci.bat E:\\GeoWorld
                              sulla chiavetta: il progetto, l'ambiente Python
                              pronto, il kit di riserva, i dati scaricati
    2. COSTRUISCI (offline)   E:\\GeoWorld\\Pipeline\\trasferisci.bat D:\\GeoWorld
                              (dalla chiavetta al disco), poi
                              D:\\GeoWorld\\Pipeline\\costruisci-database.bat
    3. UNREAL                 sulla stessa macchina (D:\\GeoWorld\\TestNewIG.uproject),
                              o per un'altra:
                                  pacchetto-unreal.bat esempio F:\\GeoWorld-Unreal
                              il progetto, i Binaries compilati e il database, che
                              si apre da solo al Play

UNA COPIA SOLA, IN TUTTE E DUE LE DIREZIONI. Lo stesso comando copia dalla
macchina alla chiavetta e dalla chiavetta alla macchina: la cartella da cui lo
si lancia e' l'origine. Copia solo i file che mancano o che nell'origine sono
piu' nuovi (o di dimensione diversa), e non cancella niente. Rilanciarlo dopo
un nuovo scaricamento porta solo il nuovo. Un file piu' nuovo nella
destinazione non si tocca (e lo si dice): se capita, forse si e' sbagliata
direzione.

  Le date si confrontano con 2 secondi di tolleranza: FAT32 le tiene cosi'.

L'AMBIENTE PYTHON viaggia gia' pronto (Pipeline\\ambiente: micromamba e
l'ambiente, ~1,5 GB): sulla macchina offline non c'e' niente da scaricare.
Per lui la copia e' ESATTA (uno specchio: i file che di qua non ci sono piu',
di la' si tolgono): un pacchetto aggiornato lascerebbe altrimenti accanto i
file della versione vecchia, e Python potrebbe caricare quelli.

Per riserva viaggia anche un KIT (Pipeline\\kit: i pacchetti conda e l'elenco
esatto delle versioni): se l'ambiente copiato non partisse, geoworld.bat lo
ricrea da li', senza rete ("geoworld ambiente offline").

Solo la libreria standard: deve girare anche dove c'e' poco.
"""

from __future__ import annotations

import datetime
import fnmatch
import glob
import os
import shutil
import subprocess
import time
from typing import Callable

#: Cartelle che non viaggiano mai (per nome, a qualunque profondita').
NEVER = frozenset({".git", ".vs", ".idea", "__pycache__", ".pytest_cache", "Intermediate", "Saved",
                   "DerivedDataCache", "_work", "_stadi"})
#: Prodotti della compilazione di Unreal.
BINARIES = frozenset({"Binaries"})
#: File che non viaggiano (scaricamenti a meta', copie a meta').
NEVER_SUFFIXES = (".part", ".part.info.json", ".tmp")
#: Le cose pesanti della pipeline, che viaggiano a parte (o non viaggiano).
PIPELINE_HEAVY = ("Pipeline/ambiente", "Pipeline/dati", "Pipeline/dataset", "Pipeline/kit",
                  "Pipeline/ultima_destinazione.txt")
#: Il foglio che ogni copia scrive per conto suo (non si porta da una all'altra).
README_NAME = "GEOWORLD-LEGGIMI.txt"

#: Tolleranza sulla data per dire "uguale": FAT32 la tiene a 2 secondi.
DATE_TOLERANCE_S = 2.0
#: Il file piu' grande che FAT32 sa tenere.
FAT32_LIMIT = 4 * 1024 ** 3 - 1


class TransferError(Exception):
    """Un problema da dire in una riga (spazio, destinazione sbagliata, FAT32)."""


def _inside(child: str, parent: str) -> bool:
    """child sta dentro parent (o e' parent)? Dischi diversi: no."""
    child, parent = os.path.normcase(os.path.abspath(child)), os.path.normcase(os.path.abspath(parent))
    try:
        return os.path.commonpath([child, parent]) == parent
    except ValueError:
        return False


def _compare(source: str, target: str) -> str:
    """'same', 'newer' (l'origine e' da copiare), 'older' (la destinazione e' piu' nuova), 'missing'."""
    try:
        first = os.stat(source)
        second = os.stat(target)
    except FileNotFoundError:
        return "missing"
    if first.st_size == second.st_size and abs(first.st_mtime - second.st_mtime) <= DATE_TOLERANCE_S:
        return "same"
    if second.st_mtime - first.st_mtime > DATE_TOLERANCE_S:
        return "older"
    return "newer"


def _copy(origin: str, destination: str, size: int) -> None:
    os.makedirs(os.path.dirname(destination), exist_ok=True)
    temporary = destination + ".tmp"
    try:
        shutil.copy2(origin, temporary)
        os.replace(temporary, destination)
    except OSError as error:
        try:
            os.remove(temporary)
        except OSError:
            pass
        if size > FAT32_LIMIT:
            raise TransferError(
                f"non riesco a copiare {origin} ({size / 1024 ** 3:.1f} GB): se la chiavetta e' FAT32 non tiene "
                "file oltre i 4 GB. Formattala exFAT o NTFS (tasto destro sull'unita', Formatta).") from error
        raise TransferError(f"non riesco a copiare {origin} in {destination}: {error}") from error


def sync_tree(source: str, target: str, *, skip_dirs: frozenset | set = frozenset(), skip_paths: tuple = (),
              skip_files: tuple = (), mirror: bool = False, report: Callable[[str], None] = print,
              dry_run: bool = False, label: str = "") -> dict:
    """
    Copia `source` in `target`, solo i file che mancano o sono cambiati.

    skip_dirs:  nomi di cartelle da saltare ovunque;
    skip_paths: percorsi relativi (con /) da saltare, cartelle o file;
    skip_files: modelli di nomi di file da saltare ovunque (log*.txt);
    mirror:     copia esatta: si copia anche se la destinazione e' piu' nuova, e
                si tolgono i file che nell'origine non ci sono (saltati esclusi).

    Ritorna i file copiati, i byte, quelli gia' a posto, quelli piu' nuovi nella
    destinazione (lasciati), quelli tolti.
    """
    result = {"copied": 0, "bytes": 0, "kept": 0, "newer_there": 0, "removed": 0}
    if not os.path.isdir(source):
        return result
    skip_paths = tuple(path.strip("/").replace("\\", "/") for path in skip_paths)
    last = time.time()
    seen = set()

    def wanted_file(relative: str, name: str) -> bool:
        return (not name.endswith(NEVER_SUFFIXES) and relative not in skip_paths
                and not any(fnmatch.fnmatch(name, pattern) for pattern in skip_files))

    for directory, directories, files in os.walk(source):
        relative_dir = os.path.relpath(directory, source).replace("\\", "/")
        relative_dir = "" if relative_dir == "." else relative_dir
        directories[:] = sorted(name for name in directories
                                if name not in skip_dirs and f"{relative_dir}/{name}".strip("/") not in skip_paths)
        for name in sorted(files):
            relative = f"{relative_dir}/{name}".strip("/")
            if not wanted_file(relative, name):
                continue
            seen.add(relative)
            origin = os.path.join(directory, name)
            destination = os.path.join(target, *relative.split("/"))
            state = _compare(origin, destination)
            if state == "same":
                result["kept"] += 1
                continue
            if state == "older" and not mirror:
                result["newer_there"] += 1
                continue
            size = os.path.getsize(origin)
            if not dry_run:
                _copy(origin, destination, size)
            result["copied"] += 1
            result["bytes"] += size
            if not dry_run and time.time() - last >= 5.0:
                last = time.time()
                report(f"    {label}{result['copied']} file, {result['bytes'] / 1e6:,.0f} MB ...")

    if mirror and os.path.isdir(target):
        for directory, directories, files in os.walk(target, topdown=False):
            relative_dir = os.path.relpath(directory, target).replace("\\", "/")
            relative_dir = "" if relative_dir == "." else relative_dir
            parts = relative_dir.split("/") if relative_dir else []
            if any(part in skip_dirs for part in parts) or any(
                    relative_dir == path or relative_dir.startswith(path + "/") for path in skip_paths):
                continue
            for name in files:
                relative = f"{relative_dir}/{name}".strip("/")
                if relative in seen or not wanted_file(relative, name):
                    continue
                if not dry_run:
                    os.remove(os.path.join(directory, name))
                result["removed"] += 1
            if relative_dir and not dry_run:
                try:
                    os.rmdir(directory)   # solo se e' rimasta vuota
                except OSError:
                    pass
    return result


# =============================================================================
#  Il kit di riserva: l'ambiente ricreabile senza rete
# =============================================================================

KIT_SPEC = "geoworld-explicit.txt"
KIT_STAMP = "geoworld-environment.yml"


def _mamba(tools: str) -> str | None:
    for candidate in (os.path.join(tools, "micromamba.exe"), os.path.join(tools, "bin", "micromamba")):
        if os.path.exists(candidate):
            return candidate
    return None


def kit_plan(pipeline_dir: str, *, runner=None) -> dict:
    """
    Che cosa andrebbe nel kit: l'elenco esatto dei pacchetti dell'ambiente
    (micromamba env export --explicit) e i loro file, dalla cache di micromamba
    (ambiente\\radice\\pkgs). {"error": "..."} se non si puo'.
    """
    tools = os.path.join(pipeline_dir, "ambiente")
    mamba = _mamba(tools)
    environment = os.path.join(tools, "env")
    root = os.path.join(tools, "radice")
    if not mamba or not os.path.isdir(environment):
        return {"error": "niente ambiente da cui farlo (su una macchina online lancia prima geoworld.bat)"}
    if not os.path.isdir(os.path.join(root, "pkgs")):
        return {"error": "la cache dei pacchetti non c'e' (l'ambiente non e' stato fatto qui)"}
    runner = runner or (lambda arguments: subprocess.run(arguments, capture_output=True, text=True))
    base = [mamba, "env", "export", "--no-rc", "--root-prefix", root, "--prefix", environment, "--explicit"]
    try:
        result = runner(base + ["--md5"])
        if getattr(result, "returncode", 1) != 0:
            result = runner(base)
    except OSError as error:
        return {"error": f"micromamba non parte ({error})"}
    text = getattr(result, "stdout", "") or ""
    if getattr(result, "returncode", 1) != 0 or "@EXPLICIT" not in text:
        return {"error": "micromamba non ha dato l'elenco dei pacchetti"}
    wanted = []
    for line in text.splitlines():
        line = line.strip()
        if line and not line.startswith(("#", "@")):
            wanted.append(line.split("#", 1)[0].rsplit("/", 1)[-1])
    present = {os.path.basename(path): path for path in glob.glob(os.path.join(root, "pkgs", "*"))}
    return {"spec": text, "mamba": mamba, "stamp": os.path.join(environment, KIT_STAMP),
            "files": [present[name] for name in wanted if name in present],
            "missing": [name for name in wanted if name not in present]}


def write_kit(plan: dict, kit_dir: str, *, dry_run: bool = False) -> dict:
    """Il kit: l'elenco, il micromamba, l'environment.yml da cui viene l'ambiente, i pacchetti."""
    result = {"copied": 0, "bytes": 0, "kept": 0, "newer_there": 0, "removed": 0}
    extras = [plan["mamba"]] + ([plan["stamp"]] if os.path.exists(plan["stamp"]) else [])
    items = [(path, kit_dir) for path in extras] + [(path, os.path.join(kit_dir, "pkgs")) for path in plan["files"]]
    for path, folder in items:
        destination = os.path.join(folder, os.path.basename(path))
        if _compare(path, destination) == "same":
            result["kept"] += 1
            continue
        size = os.path.getsize(path)
        if not dry_run:
            _copy(path, destination, size)
        result["copied"] += 1
        result["bytes"] += size
    if not dry_run:
        os.makedirs(kit_dir, exist_ok=True)
        with open(os.path.join(kit_dir, KIT_SPEC), "w", encoding="utf-8") as handle:
            handle.write(plan["spec"])
    return result


# =============================================================================
#  Trasferire (macchina -> chiavetta, chiavetta -> macchina)
# =============================================================================


def _free_bytes(path: str) -> int | None:
    probe = os.path.abspath(path)
    while not os.path.exists(probe):
        parent = os.path.dirname(probe)
        if parent == probe:
            return None
        probe = parent
    try:
        return shutil.disk_usage(probe).free
    except OSError:
        return None


def _say(result: dict, what: str, report: Callable[[str], None]) -> None:
    line = (f"  {what:<26} {result['copied']:7d} file copiati ({result['bytes'] / 1e6:,.0f} MB), "
            f"{result['kept']} gia' a posto")
    if result.get("removed"):
        line += f", {result['removed']} tolti"
    report(line)
    if result.get("newer_there"):
        report(f"  {'':<26} {result['newer_there']} file sono PIU' NUOVI nella destinazione: lasciati com'erano "
               "(la direzione e' giusta? si lancia dalla copia da cui si parte)")


def _run_jobs(jobs: list, destination: str, *, report: Callable[[str], None], dry_run: bool,
              ignore_space: bool) -> dict:
    """Prima conta (senza copiare) e guarda lo spazio, poi copia."""
    planned = sum(job["run"](True)["bytes"] for job in jobs)
    free = _free_bytes(destination)
    report(f"Da copiare: {planned / 1e9:,.2f} GB" + (f"   (liberi nella destinazione: {free / 1e9:,.1f} GB)"
                                                      if free is not None else ""))
    if free is not None and planned > free * 0.98 and not ignore_space and not dry_run:
        raise TransferError(f"nella destinazione ci sono {free / 1e9:,.1f} GB liberi, ne servono "
                            f"{planned / 1e9:,.1f}: libera spazio o usa un disco piu' grande "
                            "(--ignore-space per provarci lo stesso)")
    results = {}
    for job in jobs:
        results[job["label"]] = job["run"](dry_run)
        _say(results[job["label"]], job["label"], report)
    return results


def transfer(repo_root: str, destination: str, *, include_data: bool = True, databases: tuple = (),
             with_binaries: bool = False, with_kit: bool = True, report: Callable[[str], None] = print,
             dry_run: bool = False, ignore_space: bool = False, runner=None) -> dict:
    """
    La cartella del progetto (codice, Unreal, documenti), l'ambiente Python, il
    kit di riserva, i dati scaricati e, se chiesti, dei database costruiti.
    """
    repo_root = os.path.abspath(repo_root)
    destination = os.path.abspath(destination)
    if _inside(destination, repo_root) or _inside(repo_root, destination):
        raise TransferError(f"la destinazione {destination} e la cartella da copiare {repo_root} si contengono: "
                            "scegli una cartella fuori (es. E:\\GeoWorld)")
    pipeline = os.path.join(repo_root, "Pipeline")
    if not os.path.isdir(pipeline):
        raise TransferError(f"{repo_root} non sembra la cartella di GeoWorld (manca Pipeline)")
    skip = NEVER | (frozenset() if with_binaries else BINARIES)
    target_pipeline = os.path.join(destination, "Pipeline")
    tools = os.path.join(pipeline, "ambiente")
    report(f"Da   : {repo_root}")
    report(f"A    : {destination}" + ("   (prova: niente copiato)" if dry_run else ""))

    def tree(label: str, source: str, target: str, **kwargs) -> dict:
        return {"label": label, "run": lambda simulate: sync_tree(source, target, report=report, dry_run=simulate,
                                                                  label=f"{label}: ", **kwargs)}

    jobs = [tree("progetto (codice, Unreal)", repo_root, destination, skip_dirs=skip,
                 skip_paths=PIPELINE_HEAVY + (README_NAME,))]
    if os.path.isdir(os.path.join(tools, "env")):
        jobs.append(tree("micromamba", tools, os.path.join(target_pipeline, "ambiente"),
                         skip_paths=("radice", "env")))
        jobs.append(tree("ambiente Python", os.path.join(tools, "env"),
                         os.path.join(target_pipeline, "ambiente", "env"),
                         mirror=True))
    else:
        report("  (l'ambiente Python non c'e': su una macchina online lancia una volta geoworld.bat)")
    if with_kit:
        kit_target = os.path.join(target_pipeline, "kit")
        if os.path.isdir(os.path.join(tools, "radice", "pkgs")):
            plan = kit_plan(pipeline, runner=runner)
            if "error" in plan:
                report(f"  (kit di riserva: {plan['error']}; l'ambiente copiato basta)")
            else:
                if plan["missing"]:
                    report(f"  (kit di riserva: {len(plan['missing'])} pacchetti non sono nella cache, il kit e' "
                           "incompleto; l'ambiente copiato basta)")
                jobs.append({"label": "kit di riserva",
                             "run": lambda simulate: write_kit(plan, kit_target, dry_run=simulate)})
        elif os.path.isdir(os.path.join(pipeline, "kit")):
            # Questa copia viene dalla chiavetta: il kit si porta com'e'.
            jobs.append(tree("kit di riserva", os.path.join(pipeline, "kit"), kit_target))
    if include_data:
        jobs.append(tree("dati scaricati", os.path.join(pipeline, "dati"), os.path.join(target_pipeline, "dati"),
                         skip_dirs=skip))
    for name in databases:
        source = os.path.join(pipeline, "dataset", name)
        if not os.path.isdir(source):
            report(f"  (database {name}: non c'e' in {source})")
            continue
        jobs.append(tree(f"database {name}", source, os.path.join(target_pipeline, "dataset", name), skip_dirs=skip))

    results = _run_jobs(jobs, destination, report=report, dry_run=dry_run, ignore_space=ignore_space)
    if not dry_run:
        with open(os.path.join(destination, README_NAME), "w", encoding="utf-8") as handle:
            handle.write(TRANSFER_README.format(when=datetime.datetime.now().isoformat(timespec="minutes"),
                                                origin=repo_root))
    total = sum(item["bytes"] for item in results.values())
    report(f"{'Da copiare' if dry_run else 'Copiati'} {total / 1e9:,.2f} GB in tutto.")
    return results


TRANSFER_README = """GeoWorld, copiato il {when} da {origin}

Questa cartella e' il progetto intero, con l'ambiente Python gia' pronto e i
dati scaricati: non serve internet.

SULLA MACCHINA CHE COSTRUISCE (anche offline)
  1. Copiala su un disco locale (costruire dalla chiavetta e' lentissimo):
        Pipeline\\trasferisci.bat D:\\GeoWorld
     Le volte dopo porta solo quello che e' cambiato.
  2. D:\\GeoWorld\\Pipeline\\costruisci-database.bat
  3. Unreal: D:\\GeoWorld\\TestNewIG.uproject, e geo.Database.Open (e' negli
     appunti alla fine del punto 2). Per un'altra macchina:
        D:\\GeoWorld\\Pipeline\\pacchetto-unreal.bat <profilo> F:\\GeoWorld-Unreal

SE L'AMBIENTE PYTHON NON PARTE
  Pipeline\\geoworld.bat ambiente offline   (lo ricrea dal kit, senza rete)

Tutto: docs\\tre-macchine.md
"""


# =============================================================================
#  Il pacchetto per Unreal: il progetto e un database costruito
# =============================================================================

SETTINGS_SECTION = "[/Script/GeoCore.GeoWorldSettings]"


def set_database_on_start(ini_path: str, value: str) -> None:
    """Scrive DatabaseOnStart=<value> nella sezione del plugin (la crea se manca), lasciando il resto com'e'."""
    try:
        with open(ini_path, "r", encoding="utf-8-sig") as handle:
            lines = handle.read().splitlines()
    except FileNotFoundError:
        lines = []
    output, in_section, written = [], False, False
    for line in lines:
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            if in_section and not written:
                # La sezione finisce qui: la riga va in fondo a lei, prima delle righe vuote.
                blanks = 0
                while output and not output[-1].strip():
                    output.pop()
                    blanks += 1
                output.append(f"DatabaseOnStart={value}")
                output.extend([""] * blanks)
                written = True
            in_section = stripped == SETTINGS_SECTION
        elif in_section and stripped.split("=", 1)[0].strip() == "DatabaseOnStart":
            if not written:
                output.append(f"DatabaseOnStart={value}")
                written = True
            continue
        output.append(line)
    if not written:
        if not in_section:
            if output and output[-1].strip():
                output.append("")
            output.append(SETTINGS_SECTION)
        else:
            while output and not output[-1].strip():
                output.pop()
        output.append(f"DatabaseOnStart={value}")
    os.makedirs(os.path.dirname(ini_path) or ".", exist_ok=True)
    with open(ini_path, "w", encoding="utf-8") as handle:
        handle.write("\n".join(output) + "\n")


def package_unreal(repo_root: str, profile: str, destination: str, *, with_binaries: bool = True,
                   with_pipeline: bool = False, report: Callable[[str], None] = print, dry_run: bool = False,
                   ignore_space: bool = False) -> dict:
    """
    Il progetto Unreal (senza la pipeline, se non chiesta), i Binaries compilati
    (se ci sono: chi lo apre non deve compilare, se ha la stessa versione di
    Unreal) e il database costruito in Database\\<profilo>, con
    DatabaseOnStart=Database/<profilo>: al Play si apre da solo. Il percorso e'
    relativo alla cartella del progetto: il pacchetto si mette dove si vuole.
    """
    repo_root = os.path.abspath(repo_root)
    destination = os.path.abspath(destination)
    source_database = os.path.join(repo_root, "Pipeline", "dataset", profile)
    if not os.path.exists(os.path.join(source_database, "database.json")):
        raise TransferError(f"il database '{profile}' non e' costruito ({source_database}): "
                            "prima costruisci-database.bat")
    if _inside(destination, repo_root) or _inside(repo_root, destination):
        raise TransferError(f"la destinazione {destination} e il progetto {repo_root} si contengono: "
                            "scegli una cartella fuori")
    skip = NEVER | (frozenset() if with_binaries else BINARIES)
    report(f"Pacchetto Unreal '{profile}' in {destination}" + ("   (prova: niente copiato)" if dry_run else ""))
    # DefaultGame.ini si rifa' ogni volta (quello del progetto + DatabaseOnStart): copiato e basta, la
    # seconda volta quello del pacchetto sarebbe "piu' nuovo" e non si aggiornerebbe.
    settings = "Config/DefaultGame.ini"
    heavy = PIPELINE_HEAVY + (() if with_pipeline else ("Pipeline",)) + ("Database", README_NAME, settings)
    database_target = os.path.join(destination, "Database", profile)
    jobs = [
        {"label": "progetto Unreal",
         "run": lambda simulate: sync_tree(repo_root, destination, skip_dirs=skip, skip_paths=heavy, report=report,
                                           dry_run=simulate, label="progetto: ")},
        {"label": f"database {profile}",
         "run": lambda simulate: sync_tree(source_database, database_target, skip_dirs=NEVER,
                                           skip_files=("log*.txt", "stato.json"), report=report, dry_run=simulate,
                                           label="database: ")},
    ]
    results = _run_jobs(jobs, destination, report=report, dry_run=dry_run, ignore_space=ignore_space)
    has_binaries = os.path.isdir(os.path.join(repo_root, "Binaries")) or bool(
        glob.glob(os.path.join(repo_root, "Plugins", "*", "Binaries")))
    if with_binaries and not has_binaries:
        report("  (Binaries: non ci sono, il progetto non e' ancora stato compilato qui: chi lo apre lo compila)")
    if not dry_run:
        ini = os.path.join(destination, *settings.split("/"))
        os.makedirs(os.path.dirname(ini), exist_ok=True)
        if os.path.exists(os.path.join(repo_root, *settings.split("/"))):
            shutil.copyfile(os.path.join(repo_root, *settings.split("/")), ini)
        elif os.path.exists(ini):
            os.remove(ini)
        set_database_on_start(ini, f"Database/{profile}")
        with open(os.path.join(destination, README_NAME), "w", encoding="utf-8") as handle:
            handle.write(UNREAL_README.format(profile=profile))
    report(f"  Config\\DefaultGame.ini: DatabaseOnStart=Database/{profile} (si apre da solo al Play)")
    return results


UNREAL_README = """GeoWorld per Unreal, con il database '{profile}'

  TestNewIG.uproject    il progetto: doppio clic. Se ci sono i Binaries e la
                        versione di Unreal e' la stessa, si apre senza compilare;
                        altrimenti tasto destro, Generate Visual Studio project
                        files, e Build.
  Database\\{profile}\\   il database costruito

Al Play il database si apre da solo: Project Settings -> Plugins -> GeoWorld
-> Database On Start = Database/{profile} (relativo alla cartella del progetto).
A mano, dalla console: geo.Database.Open "Database/{profile}"
"""
