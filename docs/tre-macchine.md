# Tre macchine: chi scarica, chi costruisce, chi mostra

> Una macchina con internet veloce scarica; una potente, **senza internet**,
> costruisce; Unreal mostra (sulla stessa macchina potente o su un'altra). Fra
> l'una e l'altra una chiavetta (o un disco USB). Tre bat: `trasferisci.bat`,
> `costruisci-database.bat`, `pacchetto-unreal.bat`.

---

## In breve

```
 MACCHINA A (internet)            CHIAVETTA                MACCHINA B (offline, potente)
 ─────────────────────            ─────────                ─────────────────────────────
 scarica-database.bat italia
 trasferisci.bat E:\GeoWorld ──►  E:\GeoWorld  ──►  E:\GeoWorld\Pipeline\trasferisci.bat D:\GeoWorld
                                                     D:\GeoWorld\Pipeline\costruisci-database.bat italia
                                                     D:\GeoWorld\TestNewIG.uproject  (Unreal, qui)
                                                       oppure, per una terza macchina:
                                                     pacchetto-unreal.bat italia F:\GeoWorld-Unreal
```

La volta dopo è uguale: `scarica-database` riscarica solo quello che è cambiato
sul server, `trasferisci` porta solo quello che è cambiato, `costruisci-database`
rifà solo gli strati toccati.

---

## 1. La macchina che scarica (A, con internet)

1. La prima volta: `Pipeline\geoworld.bat` (doppio clic). Prepara l'ambiente
   Python in `Pipeline\ambiente` (5-15 minuti, ~1 GB). Lo fa da solo anche il
   bat del punto 2.
2. `scarica-database.bat` → il profilo (es. `italia`). I dati in `Pipeline\dati`.
3. `trasferisci.bat` → dove: `E:\GeoWorld` (la chiavetta). Doppio clic: chiede
   dove, e la volta dopo propone la stessa cartella.

Che cosa va sulla chiavetta:

| Cosa | Da dove | Perché |
|---|---|---|
| il progetto: `TestNewIG.uproject`, `Config`, `Source`, `Plugins`, `docs`, `Pipeline` (il codice) | la cartella del progetto | per costruire e per Unreal |
| **l'ambiente Python, pronto** | `Pipeline\ambiente` (micromamba ed `env`, ~1,5 GB) | dall'altra parte non c'è niente da scaricare |
| il **kit** di riserva | `Pipeline\kit`: i pacchetti conda e l'elenco esatto delle versioni | se l'ambiente copiato non partisse, lo si rifà senza rete |
| i dati scaricati | `Pipeline\dati` | quello che si costruisce |

Che cosa **non** va: `.git`, `Binaries`, `Intermediate`, `Saved`,
`DerivedDataCache` (si rifanno; `--with-binaries` per portare i Binaries), i
database costruiti in `Pipeline\dataset` (`--database italia` per portarne
uno), gli scaricamenti a metà (`.part`), gli intermedi (`_work`).

Prima di copiare conta quanto c'è da copiare e guarda lo spazio libero: se non
basta si ferma prima di cominciare (non a metà).

---

## 2. La macchina che costruisce (B, senza internet)

1. **Dalla chiavetta al disco**: `E:\GeoWorld\Pipeline\trasferisci.bat D:\GeoWorld`.
   È lo stesso bat: copia dalla cartella da cui lo si lancia. Costruire
   direttamente dalla chiavetta si può, ma è lentissimo (milioni di tile
   piccole).
2. `D:\GeoWorld\Pipeline\costruisci-database.bat` → il profilo (Invio = quello
   scaricato di là). Nessuna rete: tutti gli strati si fanno dai file in
   `Pipeline\dati`.
3. Unreal, qui: `D:\GeoWorld\TestNewIG.uproject`, e in console
   `geo.Database.Open "..."` (è negli appunti alla fine del punto 2).

Le volte dopo: scarica su A, `trasferisci` su A (porta solo il nuovo),
`trasferisci` su B dalla chiavetta (idem), `costruisci-database` su B (rifà solo
gli strati toccati).

### Sfruttare la macchina potente

`costruisci-database.bat` usa già **tutti i core** (`--jobs`, di serie tutti)
e fa **tre stadi insieme** (`--parallel 3`). Su una macchina con tanti core e
tanta RAM:

```bat
costruisci-database.bat italia --parallel 5
```

Cinque è il massimo che serve: dopo il terreno possono girare insieme
ortofoto, strade, acqua, vegetazione ed edifici; i materiali aspettano tutti.
I core si dividono fra gli stadi che partono insieme. Terreno, strade, acqua,
materiali ed **edifici** lavorano a blocchi in più processi (per gli edifici:
la lettura del file OSM è una passata sola, poi i blocchi da ~20 km vanno in
parallelo); le ortofoto e la vegetazione sono un processo ciascuno, ed è per
questo che conviene farle girare accanto agli altri. Se la RAM non basta (lo
si vede dal disco che lavora senza sosta, o da uno stadio che muore senza
errore): `--parallel 2`.

### Perché l'ambiente Python funziona senza internet

`geoworld.bat` per prima cosa guarda se l'ambiente c'è ed è quello di
`environment.yml` (l'ambiente ne tiene una copia, `env\geoworld-environment.yml`).
Se sì, parte subito: **micromamba non serve**, e non si scarica niente. Una
copia arrivata con la chiavetta è proprio così.

Un ambiente conda si può spostare in un'altra cartella? Su Windows, per quello
che usa la pipeline, sì: Python trova la sua libreria partendo da dove sta
`python.exe`, e le variabili di GDAL e PROJ (`GDAL_DATA`, `PROJ_DATA`) le
mettono gli script di attivazione partendo da `CONDA_PREFIX`, che `geoworld.bat`
imposta alla cartella nuova. Restano percorsi vecchi solo in file che la
pipeline non legge (i `.pc` per compilare, i registri di conda).

Se l'ambiente copiato non partisse comunque, o se `environment.yml` è cambiato:

```bat
Pipeline\geoworld.bat ambiente offline
```

lo rifà dal **kit**, senza rete: copia i pacchetti nella cache di micromamba
(`ambiente\radice\pkgs`) e chiede a micromamba di creare l'ambiente da un
**elenco esplicito** (`@EXPLICIT`: il file esatto di ogni pacchetto, niente da
risolvere) con `--offline`. `geoworld.bat` prende questa strada anche da solo,
quando l'ambiente va rifatto e il kit è stato fatto per lo stesso
`environment.yml`.

### Perché non si ricostruisce tutto dopo la copia

Ogni strato ricorda l'impronta dei suoi ingressi, e la confronta per decidere se
rifarsi (capitolo 26 del manuale). Se nell'impronta ci fosse la data dei file,
la copia la cambierebbe (FAT32 la arrotonda a 2 secondi, una copia fatta male
la mette a oggi), e la macchina B ricostruirebbe tutto da capo. Per i file
**scaricati**, quindi, l'impronta ha la dimensione e la **versione del server**
(l'ETag o la data di modifica sul server, ricordate nel `<file>.info.json`
accanto al file, che viaggia con lui): un file è cambiato quando il server ne
ha dato un altro. Per i file **tuoi** (`--dem`, `--imagery-input`) il server non
c'è, e resta la data.

E i database costruiti prima di questo cambio? Le loro impronte avevano la
data: confrontate con quelle nuove sarebbero tutte diverse, e al primo giro si
ricostruirebbe tutto. Quindi `stato.json` ha una versione
(`fingerprintVersion`): se è quella vecchia, per ogni strato si ricalcola
l'impronta *come la faceva la versione vecchia*; se è uguale a quella scritta
(i file sono ancora quelli) la si sostituisce con la nuova, e lo strato resta
fatto. Se è diversa, i file sono cambiati davvero, e lo strato si rifà come
sempre. (Un test fissa il formato vecchio, `[nome, dimensione, data]` per ogni
file; ed è stato confrontato, stadio per stadio, con quello che calcolava il
codice di prima.)

E la costruzione non chiede niente alla rete, neanche per il piano (le
dimensioni dei file sul server servono solo a chi scarica): i test lo
controllano sostituendo gli scaricatori con funzioni che falliscono.

---

## 3. Unreal

**Sulla stessa macchina B**: `D:\GeoWorld\TestNewIG.uproject`, come sempre.

**Su un'altra macchina**:

```bat
D:\GeoWorld\Pipeline\pacchetto-unreal.bat italia F:\GeoWorld-Unreal
```

Nella destinazione:

```
F:\GeoWorld-Unreal\
  TestNewIG.uproject, Config, Source, Plugins, docs
  Binaries\, Plugins\GeoWorld\Binaries\     compilati (--no-binaries per lasciarli)
  Database\italia\                          il database, senza intermedi e log
  GEOWORLD-LEGGIMI.txt
```

e in `Config\DefaultGame.ini`, nella sezione del plugin:

```ini
[/Script/GeoCore.GeoWorldSettings]
DatabaseOnStart=Database/italia
```

Al Play il database si apre da solo. Il percorso è **relativo alla cartella del
progetto** (`UGeoDatabaseSubsystem::ResolveFolder` lo cerca lì per primo), quindi
la cartella si può spostare dove si vuole. Con i `Binaries` e la stessa
versione di Unreal il progetto si apre senza compilare; altrimenti tasto destro
sul `.uproject`, *Generate Visual Studio project files*, e Build (serve Visual
Studio). La pipeline non c'è (`--with-pipeline` per metterla).

Il `DefaultGame.ini` del pacchetto si rifà ogni volta da quello del progetto
(più la riga): il progetto originale non si tocca.

---

## Una copia sola, nelle due direzioni

`trasferisci` copia un file se nella destinazione **manca**, o se nell'origine
è **più nuovo** o di **dimensione diversa**. Non cancella niente (con
un'eccezione, sotto). Le date si confrontano con 2 secondi di tolleranza:
FAT32 le tiene così.

Un file **più nuovo nella destinazione** non si tocca, e alla fine lo si dice:
«N file sono PIÙ NUOVI nella destinazione: lasciati com'erano». Se capita, forse
si è lanciato il bat dalla parte sbagliata (dalla macchina B verso la chiavetta,
invece che dalla chiavetta verso B): così non si cancella il lavoro.

L'eccezione è l'**ambiente Python**: per lui la copia è uno **specchio** (i file
che di qua non ci sono più, di là si tolgono, e conta l'origine anche se più
vecchia). Perché? Quando un pacchetto si aggiorna, i file della versione
vecchia spariscono; se di là restassero, accanto a quelli nuovi, Python
potrebbe caricare un pezzo dell'una e un pezzo dell'altra. E le date dei file
di un pacchetto sono quelle dentro l'archivio del pacchetto: una versione più
vecchia ha file più vecchi, che con la regola «più nuovo» non passerebbero.

---

## La chiavetta

- **exFAT o NTFS, non FAT32**: FAT32 non tiene file oltre i 4 GB (l'estratto di
  OpenStreetMap dell'Italia è vicino ai 2 GB, ma le cose crescono). Se capita, il
  messaggio lo dice.
- Quanto serve: l'ambiente ~1,5 GB, il kit ~0,5 GB, i dati dell'`esempio` ~2 GB,
  dell'Italia intera ~32 GB con le ortofoto (le stime del piano: `geoworld
  database italia --dry-run`). Una chiavetta da 64 GB basta; il database
  costruito dell'Italia (~14 GB) resta sulla macchina B, e va su un disco solo
  se lo si porta a Unreal su un'altra macchina.
- Una copia interrotta (chiavetta tolta, spazio finito) non lascia file a metà:
  ogni file si copia in un `.tmp` e si rinomina alla fine. Si rilancia, e
  riprende.

---

## Perché una cartella e non un branch

L'idea di partenza era un branch "pulito" con tutto il necessario. Ma quello
che serve davvero alla macchina offline non sta bene in git: l'ambiente Python
(1,5 GB di binari, migliaia di file), i pacchetti del kit, i dati scaricati (fino
a decine di GB). Git li terrebbe per sempre nella storia, e ogni clone li
riscaricherebbe tutti.

Quindi la "versione portabile" la fa `trasferisci`: una cartella pulita (senza
`.git` né prodotti di compilazione), con dentro anche quello che git non può
tenere, aggiornata solo dove serve. Le tre "configurazioni" sono le tre cose
che si lanciano:

| Configurazione | Che cosa | Dove |
|---|---|---|
| **downloader** | `scarica-database.bat`, `trasferisci.bat` | A |
| **builder** | `trasferisci.bat` (dalla chiavetta), `costruisci-database.bat` | B |
| **Unreal** | il progetto con il database: `pacchetto-unreal.bat`, o la cartella di B | B o una terza |

---

## Se qualcosa non va

| Sintomo | Che fare |
|---|---|
| Su B `geoworld.bat` prova a scaricare micromamba | l'ambiente non è arrivato (o `environment.yml` è cambiato e il kit è vecchio): su A `geoworld.bat`, poi `trasferisci.bat` di nuovo |
| Su B Python non parte (DLL, GDAL) | `Pipeline\geoworld.bat ambiente offline` |
| `ambiente offline`: «il kit non c'è, o è per un altro environment.yml» | su A `geoworld.bat` (aggiorna l'ambiente), `trasferisci.bat`, e di qua di nuovo dalla chiavetta |
| «N file sono PIÙ NUOVI nella destinazione» | la direzione: si lancia il `trasferisci.bat` della copia **da cui** si parte |
| «non riesco a copiare ... FAT32» | formattare la chiavetta exFAT o NTFS |
| «nella destinazione ci sono X GB liberi, ne servono Y» | liberare spazio; `--no-data` per portare solo il programma |
| `costruisci-database`: «mancano dei dati» | su A `scarica-database.bat` per quel profilo, poi di nuovo `trasferisci` |
| Unreal: «Database On Start: non trovo ...database.json» | la cartella `Database\<profilo>` accanto al `.uproject` |

---

## Come è fatto

- `Pipeline/geoworld/portable.py`: `sync_tree` (la copia incrementale, lo
  specchio), `kit_plan`/`write_kit` (il kit: `micromamba env export --explicit`
  e i pacchetti dalla cache), `transfer`, `package_unreal`,
  `set_database_on_start`. Solo la libreria standard.
- `geoworld trasferisci <destinazione> [--no-data] [--database P...]
  [--with-binaries] [--no-kit] [--dry-run] [--ignore-space]`
- `geoworld pacchetto-unreal <profilo> <destinazione> [--no-binaries]
  [--with-pipeline] [--dry-run] [--ignore-space]`
- `Pipeline/trasferisci.bat`, `Pipeline/pacchetto-unreal.bat`;
  `Pipeline/geoworld.bat` (l'ambiente prima di micromamba, il kit,
  `ambiente offline`).
- C++: `UGeoDatabaseSubsystem::ResolveFolder` (i percorsi relativi dalla
  cartella del progetto).
- Test: `tests/test_portable.py` (la copia, cosa viaggia, lo specchio, il kit,
  lo spazio, FAT32, il pacchetto, l'ini, l'impronta dopo la copia, la
  costruzione senza rete), `tests/test_batch_files.py` (i bat: CRLF, le
  etichette, niente blocchi fra parentesi, l'ambiente guardato prima di
  micromamba).

### Come provarlo

1. Su A: `trasferisci.bat E:\GeoWorld --dry-run` → dice quanto copierebbe.
2. Su A: `trasferisci.bat E:\GeoWorld` → la prima volta tutto; rilanciato
   subito, «0 file copiati» ovunque.
3. Su B (scollegata dalla rete, per esserne sicuri):
   `E:\GeoWorld\Pipeline\trasferisci.bat D:\GeoWorld`, poi
   `D:\GeoWorld\Pipeline\geoworld.bat` → `check-env` tutto in verde, senza
   scaricare niente.
4. Su B: `costruisci-database.bat esempio` → tutti gli strati; rilanciato,
   tutti saltati.
5. Su B: `pacchetto-unreal.bat esempio F:\Prova`; aprire
   `F:\Prova\TestNewIG.uproject`, Play: il Golfo di Napoli si apre da solo.
6. La riserva: su B rinominare `Pipeline\ambiente\env`, lanciare
   `geoworld.bat ambiente offline` → l'ambiente si rifà senza rete.
