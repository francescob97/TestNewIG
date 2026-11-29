"""
I bat della pipeline, controllati senza Windows: le cose che cmd non perdona e
che da Linux non si vedrebbero.

- le righe finiscono con CRLF: con le sole LF cmd sbaglia i salti alle
  etichette (goto) quando il file supera certe dimensioni;
- ogni goto e ogni call :etichetta ha la sua etichetta;
- niente blocchi fra parentesi: cmd legge un blocco intero prima di
  eseguirlo, e un percorso con una ")" (C:\\Program Files (x86)\\...) lo
  chiuderebbe a meta' (la NOTA in testa a geoworld.bat);
- solo ASCII: la console di Windows non e' UTF-8, gli accenti si scrivono e'.
"""
import glob
import os
import re
import unittest

PIPELINE = os.path.join(os.path.dirname(__file__), "..")
BATCH_FILES = sorted(glob.glob(os.path.join(PIPELINE, "*.bat")))


def lines_of(path):
    with open(path, "rb") as handle:
        return handle.read().decode("ascii").split("\r\n")


class BatchFiles(unittest.TestCase):
    def test_there_are_batch_files(self):
        names = {os.path.basename(path) for path in BATCH_FILES}
        for expected in ["geoworld.bat", "scarica-database.bat", "costruisci-database.bat", "trasferisci.bat",
                         "pacchetto-unreal.bat"]:
            self.assertIn(expected, names)

    def test_crlf_and_ascii(self):
        for path in BATCH_FILES:
            with open(path, "rb") as handle:
                data = handle.read()
            self.assertNotIn(b"\n", data.replace(b"\r\n", b""), f"{path}: una riga senza CR")
            data.decode("ascii")  # solleva se non e' ASCII

    def test_every_jump_has_its_label(self):
        for path in BATCH_FILES:
            lines = lines_of(path)
            labels = {line.strip()[1:].lower() for line in lines if re.match(r"^\s*:[A-Za-z_]", line)}
            for number, line in enumerate(lines, 1):
                if line.lstrip().lower().startswith("rem"):
                    continue
                for target in re.findall(r"(?i)\b(?:goto|call)\s+:([A-Za-z_]+)", line):
                    if target.lower() != "eof":
                        self.assertIn(target.lower(), labels, f"{os.path.basename(path)}:{number} :{target}")

    def test_no_parenthesized_blocks(self):
        for path in BATCH_FILES:
            for number, line in enumerate(lines_of(path), 1):
                code = line.strip()
                if code.lower().startswith("rem") or code.startswith("::"):
                    continue
                self.assertFalse(re.search(r"\(\s*$", code) or code.startswith(")"),
                                 f"{os.path.basename(path)}:{number}: un blocco fra parentesi")

    def test_the_offline_route_does_not_need_micromamba_when_the_environment_is_there(self):
        lines = [line.strip() for line in lines_of(os.path.join(PIPELINE, "geoworld.bat"))
                 if line.strip() and not line.strip().lower().startswith("rem")]
        start = lines.index('if /i "%~1"=="ambiente" goto :environment_command')
        first_jumps = lines[start + 1:start + 5]
        self.assertTrue(first_jumps[0].startswith('if not exist "%GEO_STAMP%"'),
                        "prima si guarda se l'ambiente c'e' (una copia arrivata con la chiavetta parte subito)")
        self.assertNotIn("download_mamba", " ".join(first_jumps))


if __name__ == "__main__":
    unittest.main()
