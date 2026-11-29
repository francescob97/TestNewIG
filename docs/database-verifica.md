# Il database — come provarlo (stasera)

> Le decisioni sono in `docs/database-design.md`; il racconto per chi impara
> in `docs/manuale/26-database.md`.

## 0. Cosa è già provato qui, senza rete e senza GDAL

**Python** (`tests/test_materials.py`, 27 test; `tests/test_database.py`, 39):

- la tabella dei materiali uguale a quella del C++ (l'enum e ogni proprietà);
  il formato `.gmt` uguale (costanti, fixture); le regole: la roccia ripida o
  sopra i 2200 m, il mare e l'acqua dolce, la sabbia vicino al mare e in basso
  (non a 300 m di quota), le strade larghe quanto dicono (non a 30 m dall'asse),
  le gallerie e i sentieri che non si disegnano, i tetti con i cortili, i
  contorni con le parti saltati, le quote del terreno nel verso giusto;
- un database finto intero (terreno, acqua, strade, edifici scritti con i
  formati veri, WorldCover finto): il punto in mare è mare, quello
  sull'autostrada asfalto, il capannone lamiera; la verifica non trova niente;
  ripresa (i blocchi fatti non si rifanno), cambio degli strati (si rifà);
  le tile uniformi non si scrivono e il punto lo dice la madre;
- l'orchestratore: i profili, il piano, le due fasi, gli argomenti passati ai
  comandi (il terreno riceve solo le tile del DEM dell'area, anche se la
  cartella condivisa ne ha altre), la ripresa dopo un errore, un nuovo
  OpenStreetMap che rifà strade, acqua, edifici e materiali (e non il resto),
  un nuovo DEM che rifà tutto quello che sta sul terreno, `--redo`, una
  cartella con un altro database che si rifiuta; lo scheduler (al massimo
  N stadi insieme, acqua, vegetazione ed edifici solo dopo il terreno, i
  materiali dopo tutti, la verifica alla fine, i processori divisi, chi non
  dipende da uno stadio fallito va avanti), le opzioni passate al processo
  dello stadio; il riscaricamento solo di ciò
  che è cambiato (stessa versione: no; versione nuova: sì; senza rete o con
  `--no-update`: si tiene quello che c'è; un pezzo scaricato di una versione
  vecchia si butta).

Le mutazioni provate (la soglia della roccia, la quota, mare contro acqua
dolce, la sabbia, la battigia, i cortili, la moda e la sua priorità, la
larghezza delle strade, il verso delle coordinate, l'acqua del database,
i contorni, la ripresa, le gallerie, i tetti piani dei capannoni, le tile
uniformi, gli stadi del mare, la ripresa e la cartella sbagliata
dell'orchestratore, i file del DEM) fanno fallire almeno un test.

**C++** (`geomaterials_tests`, 25 controlli): la tabella (intervalli fisici,
l'ordine dell'inerzia termica, la lamiera, il vicino infrarosso), la fixture
scritta dalla pipeline, i rifiuti (chiave, troncato, magic, materiale futuro),
gli indici e la piramide bucata (la tile più fine sopra un punto, l'uniforme
letta dall'indice senza aprire il file).

**Quello che qui non gira**: tutto ciò che vuole GDAL o la rete (la lettura di
WorldCover, i download, il terreno con `--bbox`: per quest'ultimo c'è un test
in `test_dataset.py` che da te gira).

## 1. Dove finisce che cosa

```
Pipeline\dati\                        gli SCARICATI, condivisi fra tutti i database
    copernicus\                        il DEM, una tile per grado
    osm\                               italy\...-latest.osm.pbf (e .info.json: la versione)
    mare\                              water-polygons-split-4326.zip
    worldcover\                        ESA_WorldCover_..._Map.tif, uno per 3 gradi
    sentinel\<profilo>_<anno>_m6-7-8\   le scene senza nuvole e ordine_scene.txt
    ultimo_profilo.txt                 quello che i bat propongono con Invio

Pipeline\dataset\<profilo>\            il DATABASE COSTRUITO (es. dataset\nord-ovest)
    terreno\ ortofoto\ strade\ acqua\ vegetazione\ edifici\ materiali\
    database.json                      quello che legge geo.Database.Open
    LEGGIMI.txt, ATTRIBUZIONI.txt
    stato.json                         cosa e' fatto, con che dati
    log.txt, log_<stadio>.txt          il registro generale e quello di ogni stadio
```

(Le cartelle si cambiano con `--data` e `-o`, anche su un altro disco.)

## 2. Stasera: l'esempio (Golfo di Napoli)

Dalla cartella `Pipeline`:

1. **Doppio clic su `scarica-database.bat`**, Invio (= `esempio`). Scarica
   ~2,8 GB (il grosso: tre scene Sentinel-2 per quadrato, i poligoni del mare
   del mondo intero, l'estratto `sud` di OpenStreetMap). Non chiede altro: si
   può andare via. Alla fine dice di lanciare il secondo.
2. **Doppio clic su `costruisci-database.bat`**, Invio (propone lo stesso
   profilo). Costruisce i sette strati in `Pipeline\dataset\esempio`, li
   verifica, scrive `database.json` e mette negli appunti
   `geo.Database.Open "...\dataset\esempio"`.
3. **In Unreal (Play)**: console (tasto ~), Ctrl+V, Invio. Si aprono terreno,
   ortofoto, strade, acqua, vegetazione, edifici; la camera va a 6 km sopra il
   golfo. Il riquadro dice "Viste" se ce ne sono; `geo.Database.Info` elenca
   gli strati e quanto pesano.
4. Rilancia `costruisci-database.bat`: deve dire "già fatto, i suoi ingressi
   non sono cambiati" per ogni strato, e solo verificare.
5. Rilancia `scarica-database.bat` domani: l'estratto di OpenStreetMap sarà
   cambiato sul server e si riscarica; poi `costruisci-database.bat` rifà
   strade, acqua, edifici e materiali, e lascia il resto.

Gli stadi indipendenti girano insieme (tre alla volta, `--parallel`): a
schermo ogni minuto una riga con chi gira; i dettagli di ognuno in
`dataset\esempio\log_<stadio>.txt`. Se qualcosa si ferma, le ultime righe
del suo registro vengono a schermo; gli altri stadi vanno avanti, e
rilanciare rifà solo quello che manca.

### I materiali (i sensori)

Lo strato `materiali` si costruisce ma **Unreal non lo usa ancora** (è il
passo dei sensori). Per guardarlo:

```bat
geoworld inspect-materials dataset\esempio\materiali --at 14.2681 40.8518   :: Napoli, centro: tetti / asfalto
geoworld inspect-materials dataset\esempio\materiali --at 14.4260 40.8214   :: il Vesuvio, il cratere: roccia o suolo nudo
geoworld inspect-materials dataset\esempio\materiali --at 14.2000 40.7900   :: il golfo: mare
geoworld inspect-materials dataset\esempio\materiali\14\<x>\<y>.gmt         :: le percentuali di una tile
```

## 3. L'Italia

```bat
scarica-database italia
costruisci-database italia
```

Prima `geoworld database italia --dry-run` (dice cosa scarica e quanto disco
serve: ~25-75 GB di scaricati secondo le nuvole, qualche decina di GB di
strati). Ci vogliono **giorni**, soprattutto per le ortofoto e gli edifici.
Interrompere e rilanciare è sicuro, in tutte e due le fasi. Si può
cominciare senza le ortofoto (`--skip ortofoto`) e aggiungerle dopo.

### Scaricare a casa, costruire al lavoro (senza internet)

`docs/tre-macchine.md`, "Come provarlo": `trasferisci.bat E:\GeoWorld` qui,
`E:\GeoWorld\Pipeline\trasferisci.bat D:\GeoWorld` e
`costruisci-database.bat` di là; `pacchetto-unreal.bat` per Unreal su un'altra
macchina.

## 4. Rischi (scritto senza GDAL e senza rete)

| Dove | Rischio |
|---|---|
| WorldCover letto da `build-materials` | lo stesso codice della vegetazione (GDAL, `/vsicurl/` o i file locali), ma un percorso nuovo |
| `--bbox` del terreno | nuovo; c'è il test in `test_dataset.py` |
| le intestazioni HTTP dei server | se un server non dà né ETag né Last-Modified, il file presente si tiene (non si sa se è cambiato) |
| `--jobs` dei materiali su Windows | processi separati (come gli altri comandi): ognuno riapre WorldCover |
| `geo.Database.Open` | esegue i comandi di sempre (`geo.Terrain.Demo`, `geo.Imagery.Open`...): se uno di quelli ha un problema, si vede lì |
