# Pipeline dati di GeoWorld

Da GeoTIFF TINITALY 1.1 (o DTED, Copernicus, qualunque DEM che GDAL legge) a
piramide di tile di quote, pronta per il runtime. E poi ortofoto, strade, acqua.

## Installazione: nessuna

```bat
cd Pipeline
geoworld
```

(o doppio clic su `geoworld.bat`; su Linux e macOS `./geoworld.sh`)

La **prima volta** `geoworld`:

1. scarica **micromamba** (un solo eseguibile, ~15 MB, versione fissata e
   controllata con la sua impronta SHA-256: se il file non e' quello
   pubblicato, non lo usa);
2. prepara in `Pipeline/ambiente/` un Python con GDAL, PROJ, le griglie del
   geoide, numpy e Pillow, presi da `environment.yml` (~1 GB, da 5 a 15
   minuti secondo la rete);
3. lancia `check-env`.

Le volte dopo parte subito. Niente Miniforge, niente `conda activate`, niente
pip, niente PATH di sistema toccato: tutto sta in `Pipeline/ambiente/`.

| Comando | Cosa fa |
|---|---|
| `geoworld <comando> ...` | e' `python run.py <comando> ...` con l'ambiente giusto: **ogni comando di questa guida e della documentazione** si scrive cosi' |
| `geoworld test` | i test della pipeline |
| `geoworld ambiente rifai` | cancella e ricrea l'ambiente |
| cancellare `Pipeline/ambiente/` | toglie tutto; il prossimo `geoworld` lo rifa' |

Le versioni in `environment.yml` sono **fissate** (GDAL 3.8.5, PROJ 9.4,
numpy 1.26: quelle dei test). Se un aggiornamento del progetto le cambia,
`geoworld` se ne accorge e rifa' l'ambiente da solo.

In **PowerShell** la cartella corrente non e' nel PATH: si scrive
`.\geoworld ...`. Da un'altra cartella si puo' dare il percorso intero
(`D:\GeoWorld\Pipeline\geoworld build ...`): i percorsi relativi degli
argomenti restano relativi alla cartella da cui lanci.

### Se qualcosa non va

| Sintomo | Causa | Cosa fare |
|---|---|---|
| "non riesco a scaricare micromamba" o errori di rete durante la preparazione | niente internet, o un proxy aziendale | imposta `HTTPS_PROXY` (es. `set HTTPS_PROXY=http://proxy:8080`) e rilancia |
| la preparazione si interrompe a meta' | rete instabile | rilancia `geoworld`: riprende dai pacchetti gia' scaricati |
| errori su percorsi troppo lunghi | Windows limita i percorsi a 260 caratteri | sposta il repository in un percorso corto (`D:\GeoWorld`) |
| il disco si riempie, o OneDrive sincronizza per ore | l'ambiente pesa ~1 GB, e i dataset molto di piu' | tieni il repository fuori da OneDrive, o almeno `Pipeline\ambiente` e i dataset |
| tutto lentissimo | l'antivirus scansiona ogni file scritto | escludi `Pipeline\ambiente` e la cartella dei dataset |

### Con conda, a mano (se preferisci)

Funziona sempre anche la via classica, con Miniforge e lo stesso file:

```bat
mamba env create -f environment.yml
conda activate geoworld
python run.py check-env
```

`pip install gdal` invece **non** funziona su Windows: GDAL non ha rotelle
ufficiali su PyPI, e pip proverebbe a compilarlo.

Su Debian/Ubuntu c'e' anche la via del sistema:
`apt install gdal-bin python3-gdal python3-pyproj python3-numpy python3-pil proj-data`.

Note per Windows, in ogni caso:

* virgolette attorno ai pattern: `-i "tinitaly/*.tif"`;
* `--jobs` avvia processi separati, e su Windows ognuno reimporta GDAL: con
  poche tile conviene `--jobs 1`, il parallelismo ripaga sui livelli fini;
* l'antivirus che scansiona in tempo reale rallenta molto la scrittura di
  centinaia di migliaia di file piccoli. Vale la pena escludere la cartella di
  output.

## Un database intero: `scarica-database.bat` e `costruisci-database.bat`

Due doppi clic, e si puo' andare via: dopo il profilo non chiedono niente.

1. **`scarica-database.bat`**: elenca i profili e chiede quale (Invio =
   l'ultimo usato; la prima volta `esempio`, il Golfo di Napoli). Scarica in
   `Pipeline\dati` il DEM Copernicus, le scene Sentinel-2 senza nuvole,
   l'estratto OpenStreetMap, i poligoni del mare, WorldCover. **Rilanciarlo
   aggiorna**: riscarica solo quello che sul server e' cambiato (OpenStreetMap e
   il mare ogni giorno; il resto non cambia).
2. **`costruisci-database.bat`**: costruisce in `Pipeline\dataset\<profilo>`
   terreno, ortofoto, strade, acqua, vegetazione, edifici e materiali (i
   sensori), li verifica, scrive `database.json` e mette negli appunti il
   comando per Unreal. **Rilanciarlo** rifa' solo gli strati i cui dati sono
   cambiati (un OpenStreetMap nuovo: strade, acqua, edifici, materiali), e
   salta gli altri.
3. In Unreal (Play), console: `geo.Database.Open "<cartella>"` (e' negli
   appunti). Per aprirlo a ogni Play: Project Settings, Plugins, GeoWorld,
   Database On Start.

Dove: gli scaricati in `Pipeline\dati` (condivisi fra i database), il
database in `Pipeline\dataset\<profilo>` (con `stato.json`, `log.txt` e un
`log_<stadio>.txt` per stadio). Gli stadi che non si aspettano girano insieme
(`--parallel 3` di serie; ortofoto, strade e terreno subito, poi acqua,
vegetazione ed edifici), e i processori (`--jobs`, di serie tutti) si dividono
fra loro. Su una macchina con tanti core e tanta RAM `--parallel 5` (di piu'
non serve); con poca RAM e l'Italia intera `--parallel 2`. Anche gli edifici
lavorano a blocchi in piu' processi (`build-buildings --jobs N`).

Profili: `esempio`, `torino`, `nord-ovest`, `nord-est`, `centro`, `sud`,
`sicilia`, `sardegna`, `italia` (`geoworld database --list-profiles`). Interrotti,
si rilanciano uguali e riprendono. Da riga di comando, con le opzioni:

```bat
scarica-database italia --skip ortofoto          :: senza ortofoto (le piu' pesanti)
costruisci-database italia --skip ortofoto
geoworld database esempio --dry-run              :: solo il piano: cosa scarica, quanto disco
geoworld database esempio --phase scarica        :: = scarica-database
geoworld database esempio --phase costruisci     :: = costruisci-database
geoworld database esempio --redo strade          :: rifa' uno strato da capo (e chi ci si appoggia)
geoworld database esempio --dem "D:/tinitaly/*.tif"            :: i tuoi DEM al posto del Copernicus
geoworld database roma --bbox 12.35 41.78 12.65 42.00 --osm-area centro   :: un riquadro qualsiasi
```

Le decisioni sono in `docs/database-design.md`; come provarlo in
`docs/database-verifica.md`.

### Tre macchine: scaricare qui, costruire offline, Unreal

Scaricare su una macchina con internet, costruire su una potente senza rete,
con una chiavetta (exFAT o NTFS) in mezzo:

```bat
:: A (internet)
scarica-database.bat italia
trasferisci.bat E:\GeoWorld                    :: progetto, ambiente Python pronto, kit, dati
:: B (offline)
E:\GeoWorld\Pipeline\trasferisci.bat D:\GeoWorld  :: dalla chiavetta al disco: lo stesso bat
D:\GeoWorld\Pipeline\costruisci-database.bat italia
:: Unreal su un'altra macchina: il progetto, i Binaries e il database, che si apre da solo
D:\GeoWorld\Pipeline\pacchetto-unreal.bat italia F:\GeoWorld-Unreal
```

`trasferisci` copia solo quello che manca o e' cambiato e non cancella niente
(l'ambiente Python e' l'eccezione: per lui la copia e' esatta). Sulla macchina
offline l'ambiente arriva pronto e `geoworld.bat` non scarica niente; se
servisse rifarlo, `geoworld ambiente offline` lo rifa' dal kit. Dopo la copia
non si ricostruisce niente: l'impronta dei file scaricati e' la versione del
server, non la data. Tutto in `docs/tre-macchine.md`.

```bat
geoworld trasferisci E:\GeoWorld --dry-run           :: dice cosa copierebbe e quanto
geoworld trasferisci E:\GeoWorld --database esempio  :: anche un database costruito
geoworld trasferisci E:\GeoWorld --no-data           :: solo il programma e l'ambiente
geoworld pacchetto-unreal esempio F:\Prova --no-binaries
```

### I materiali (i sensori)

```bat
geoworld build-materials --terrain dataset/t --water dataset/a --roads dataset/s --buildings dataset/e -o dataset/m
geoworld verify-materials -o dataset/m
geoworld inspect-materials dataset/m --at 14.2681 40.8518      :: il materiale in un punto
```

Che cosa c'e' in ogni punto per un sensore (asfalto, tetti di tegole, piani o
di lamiera, mare, acqua dolce, roccia, sabbia, bosco...), con le proprieta'
dell'infrarosso, del vicino infrarosso e del radar: da WorldCover e dagli
strati del database (`geoworld/matclasses.py` spiega le regole). Lo fa da solo
`costruisci-database`.

## I tuoi DTED in un colpo: `costruisci-dted.bat`

Doppio clic su `costruisci-dted.bat` (o trascinaci sopra la cartella dei `.dt2`):

1. chiede la cartella e il nome del dataset;
2. cerca i `.dt2` anche nelle sottocartelle (`dted\E016\N38.dt2`...);
3. costruisce `Pipeline\dataset\<nome>` con il datum verticale dei DTED
   (`--vertical-crs EPSG:5773`, EGM96) e lo verifica;
4. mette negli appunti il comando per Unreal: nella console (tasto ~)
   Ctrl+V e Invio.

Da riga di comando: `costruisci-dted "D:\dati\dted" sud`. Interrotto, si
rilancia uguale e riprende. E' lo stesso di:

```bat
geoworld build -i "D:\dati\dted\**\*.dt2" -o dataset\sud --vertical-crs EPSG:5773 --name "DTED2 sud"
geoworld verify -o dataset\sud
```

`**` nei pattern scende in tutte le sottocartelle (vale per ogni comando che
prende dei file: `build`, `build-imagery`, `build-roads`, `build-water`).

## Non hai ancora i dati?

```bat
geoworld fetch --area test -o dati/copernicus
```

Scarica il Copernicus DEM GLO-30 (30 m, globale, libero, nessuna credenziale)
per l'area indicata. `--area test` e' una sola tile su Roma, 19 MB. Le altre
aree sono `roma`, `alpi`, `sicilia`, `italia`; oppure `--bbox OVEST SUD EST NORD`.
Con `--dry-run` elenca cosa scaricherebbe e quanto pesa, senza scaricare.

TINITALY (10 m, solo Italia) si scarica a mano dal sito INGV: vedi `docs/dati.md`.

## Uso

```bat
geoworld check-env                              :: sempre per primo
geoworld fetch --area test -o dati/copernicus   :: se non hai dati
geoworld build -i "dati/copernicus/*.tif" -o dataset/test
geoworld verify -o dataset/test                 :: controlla il risultato
```

Il livello massimo viene scelto da solo in base alla risoluzione del sorgente
(per TINITALY a 10 m: livello 14, passo ~9.5 m). Per una prova rapida:

```bash
geoworld build -i "tinitaly/*.tif" -o /dati/prova --max-level 11
```

Rilanciare lo stesso comando riprende da dove si era interrotto: ogni stadio
concluso viene saltato, e le tile gia' scritte non si riscrivono.

### Opzioni che contano

| Opzione | Default | A cosa serve |
|---|---|---|
| `--max-level N` | risoluzione nativa | livello piu' fine da generare |
| `--min-level N` | 0 | livello piu' grossolano (radice del quadtree) |
| `--vertical-crs` | `EPSG:3855` (EGM2008) | datum verticale del sorgente; `EPSG:5773` = EGM96 |
| `--resampling` | `bilinear` | ricampionamento della riproiezione orizzontale |
| `--jobs N` | meta' dei core | processi per il ritaglio delle tile |
| `--source-crs` | dal file | CRS del sorgente se i file non lo dichiarano (grid ESRI ASCII) |
| `--redo STADIO...` | — | invalida e riesegue gli stadi indicati |
| `--force-tiles` | off | riscrive tutte le tile anche se presenti |

### Altri comandi

```bat
geoworld check-env               :: diagnosi completa dell'ambiente
geoworld check-geoid             :: solo la griglia geoidica
geoworld fetch --area italia --dry-run -o dati    :: cosa scaricherei
geoworld verify -o dataset/italia                 :: controlla un dataset
geoworld inspect dataset/14/17525/4389.ght
geoworld test-vectors -o vettori.json   :: riferimento per il C++
```

### Strade, ferrovie, piste (Fase 8)

```bat
geoworld fetch-osm --area torino -o dati/osm           :: estratto OSM da Geofabrik
geoworld build-roads -i dati/osm/nord-ovest-latest.osm.pbf -o dataset/strade_torino --bbox 7.55 45.00 7.80 45.15
geoworld verify-roads -o dataset/strade_torino
geoworld inspect-roads dataset/strade_torino/13/8538/2044.gvt
```

Tre stadi (estrai, taglia, indici), riavviabili; il taglio va in parallelo
(`--jobs`). Serve GDAL con il driver OSM e GEOS: `check-env` lo dice. Le
decisioni sono in `docs/fase8-design.md`.

### Vegetazione (Fase 11)

Il modo comodo: doppio clic su **`costruisci-vegetazione.bat`** (o trascinaci
sopra la cartella del dataset del terreno). Chiede il dataset del terreno e il
nome, costruisce `Pipeline\dataset\vegetazione_<terreno>`, lo verifica e mette
negli appunti il comando per Unreal. Da riga di comando:
`costruisci-vegetazione dted`. Se in `Pipeline\dati\worldcover` ci sono file
WorldCover gia' scaricati, usa quelli invece della rete.

A mano:

```bat
geoworld build-vegetation --terrain dataset/terreno -o dataset/vegetazione
geoworld verify-vegetation -o dataset/vegetazione
geoworld inspect-vegetation dataset/vegetazione/13/8541/2044.gvg
```

La copertura del suolo di ESA WorldCover (10 m, gratuita, senza account) per
l'area del terreno (o `--bbox`), letta **dalla rete a pezzi**: si scaricano
solo i blocchi che servono. Senza rete: scarica i file `ESA_WorldCover_10m_2021_v200_*_Map.tif`
e passa la cartella con `--worldcover`. Riavviabile a blocchi di ~40 km
(`--force` rifà tutto). Le decisioni sono in `docs/vegetazione-design.md`.

### Edifici (Fase 10)

Il modo comodo: doppio clic su **`costruisci-edifici.bat`** (o trascinaci
sopra la cartella del dataset del terreno). Chiede il dataset del terreno,
cerca un estratto OpenStreetMap (`.osm.pbf`) in `Pipeline\dati\osm` e, se non
c'e', chiede la regione e lo scarica da Geofabrik; costruisce
`Pipeline\dataset\edifici_<terreno>`, lo verifica e mette negli appunti il
comando per Unreal. Da riga di comando:
`costruisci-edifici dted [file.osm.pbf] [nome]`.

A mano:

```bat
geoworld fetch-osm --area nord-ovest -o dati/osm
geoworld build-buildings --osm dati/osm/nord-ovest-latest.osm.pbf --terrain dataset/terreno -o dataset/edifici
geoworld verify-buildings -o dataset/edifici
geoworld inspect-buildings dataset/edifici/15/34166/8179.gbd --show 20
```

Le sagome degli edifici di OpenStreetMap (`building=*`, con i cortili, e le
parti `building:part=*`) nell'area del terreno (o `--bbox`), con altezza,
piani, tetto e colori dai tag; quando mancano, stimati dalla classe. Una tile
`.gbd` al livello 15 (~600 m) solo dove c'e' almeno un edificio. Il file
`.osm.pbf` si legge tutto una volta (per una regione qualche minuto), poi si
lavora a blocchi di ~20 km: interrotto, riparte da dove era (`--force` rifà
tutto). Dati (c) contributori di OpenStreetMap, ODbL. Le decisioni sono in
`docs/edifici-design.md`.


### Le stelle vere (Fase 12)

```bat
geoworld build-stars -o dataset/stars.gst
geoworld build-stars -o dataset/stars.gst --catalog catalog.gz     :: un catalogo gia' scaricato
```

Il **Bright Star Catalogue** di Yale (5a edizione, 9.110 stelle fino alla
magnitudine 6,5, dominio pubblico), scaricato una volta dal CDS di Strasburgo
(catalogo V/50, ~0,4 MB, accanto al file di uscita), ridotto a un file `.gst`
di 109 KB: posizione J2000, magnitudine e indice di colore, dalla stella piu'
luminosa (`geoworld/starbuild.py`). In Unreal: `geo.Sky.Catalog <il file>`.

### Entita' finte in memoria condivisa (Fase 7)

```bat
geoworld demo-entities                          :: Torino, 10 volte al secondo, Ctrl+C per fermare
geoworld demo-entities --lat 41.9 --lon 12.5    :: Roma
geoworld demo-entities --rate 1                 :: un aggiornamento al secondo: si vede il rientro
geoworld demo-entities --crowd 1000             :: piu' mille auto entro 20 km, per il carico
```

Due aerei in virata coordinata (uno a destra con l'estrapolazione negli assi
del corpo, uno a sinistra con quella del mondo), un elicottero, quattro auto
appoggiate al terreno, scritti nella memoria condivisa `GeoWorldEntities`
(`multiprocessing.shared_memory`, il formato e' in
`Source/GeoEntities/Public/Entities/SharedMemoryFormat.h`). In Unreal:
`geo.Entities.Listen`. Solo la libreria standard di Python, niente GDAL
(`geoworld/entitygen.py`). `--fixture <file>` riscrive la fixture dei test C++.

### I modelli nei formati chiusi (`.ive`, `.fbx`, ...)

GeoWorld legge da solo OpenFlight (`.flt`), OBJ e glTF (`.gltf`, `.glb`). Gli
altri formati si convertono una volta, con gli strumenti di chi li ha fatti:

```bat
geoworld convert-models D:\db\Models                     :: accanto agli originali, solo quelli da rifare
geoworld convert-models D:\db\Models -o D:\db\Convertiti :: altrove, con le sottocartelle e le texture
geoworld convert-models D:\db\Models --dry-run           :: dice cosa farebbe
geoworld convert-models D:\db\Models --blender "C:\Program Files\Blender Foundation\Blender 4.2\blender.exe"
```

| Da | A | Con |
|---|---|---|
| `.ive` `.osgb` `.osgt` `.osg` (OpenSceneGraph) | `.flt` (conserva DOF, switch, LOD; `--osg-format obj` per OBJ) | `osgconv` |
| `.fbx` | `.glb` | FBX2glTF se c'e', se no Blender |
| `.dae` `.3ds` `.blend` `.stl` `.ply` `.abc` `.usd` `.x3d` `.wrl` | `.glb` (animazioni comprese) | Blender, in background |

Come `make`: un modello gia' convertito e piu' recente dell'originale si salta
(`--force` li rifa' tutti). Gli strumenti si cercano nel PATH (Blender anche
dove lo mette l'installatore); se uno manca, i file che ne hanno bisogno si
elencano con il modo di procurarselo e il resto si converte lo stesso. Dopo
`osgconv` si controllano le texture che il `.flt` nomina: se mancano, lo dice
(succede quando le immagini erano dentro il `.ive`). Solo la libreria standard
di Python (`geoworld/modelconvert.py`). In Unreal: `geo.Entities.ModelFolder`
sulla cartella, e i nomi `.flt`/`.glb` nella tabella dei modelli
(`docs/modelli-verifica.md`).

## Stadi

| # | Stadio | Produce |
|---|---|---|
| 1 | `inventory` | `_work/source.vrt`, mosaico virtuale dei sorgenti |
| 2 | `geoid` | `_work/geoid_undulation.tif`, N sull'area (apribile in QGIS) |
| 3 | `warp` | `_work/height_L<max>.tif`, EPSG:4326 con quote ellissoidiche |
| 4 | `pyramid` | `_work/height_L<n>.tif` per ogni livello |
| 5 | `tiles` | `<level>/<x>/<y>.ght` e `<level>/index.bin` |
| 6 | `manifest` | `manifest.json` |

Gli intermedi in `_work/` si possono cancellare a piramide finita; servono solo
per riprendere un'elaborazione interrotta.

## Test

Dalla cartella `Pipeline/`:

```bash
geoworld test
```

I test di `test_resolution.py` verificano che la risoluzione del sorgente sia
misurata in metri sul terreno e non nelle unita' del CRS: e' la regressione di
un bug che portava la pipeline a chiedere il livello 24.

I test di `test_dataset.py` generano un TINITALY sintetico, ci fanno girare la
pipeline completa e verificano il risultato. Scelgono da soli il datum verticale
disponibile (EGM2008 se c'e', altrimenti EGM96).

Se nessuna griglia geoidica e' installata, i test **saltano** con un messaggio
che lo dice, invece di fallire. Se un passo della pipeline fallisce davvero, il
messaggio riporta il comando e lo stderr completo: se vedi un traceback che
finisce in `setUpClass` senza altro, stai usando una versione vecchia dei test.
