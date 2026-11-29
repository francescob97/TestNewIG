# Il database — da dati liberi a un database GeoWorld: decisioni e motivazioni

> Come provarlo: `docs/database-verifica.md`. Il racconto per chi impara:
> `docs/manuale/26-database.md`. Le fonti una per una: `docs/dati.md`.

## 1. Che cosa serve

Un database per GeoWorld sono sette strati della stessa area, costruiti dalla
pipeline con un comando ciascuno: terreno (`build`), ortofoto
(`build-imagery`), strade (`build-roads`), acqua (`build-water`), vegetazione
(`build-vegetation`), edifici (`build-buildings`) e, da adesso, i materiali per
i sensori (`build-materials`). Ogni comando vuole i suoi dati scaricati, gli
argomenti giusti, a volte un altro strato già fatto, e va lanciato
nell'ordine giusto. Farlo a mano per un'area di prova è un pomeriggio; per
l'Italia, una settimana di errori.

Quello che si vuole invece:

1. **un bat che scarica tutto** (o, le volte dopo, solo quello che è cambiato);
2. **un bat che costruisce tutto** (o solo gli strati i cui dati sono cambiati);
3. un comando in Unreal che apre tutto.

## 2. Le fonti (tutte libere, nessun account)

| Strato | Fonte | Risoluzione | Licenza | Cambia? |
|---|---|---|---|---|
| terreno | Copernicus DEM GLO-30 (bucket pubblico) | 30 m | libera con attribuzione | no |
| ortofoto | Sentinel-2 L2A, le scene meno nuvolose dell'estate, nuvole tolte | 10 m | libera (Copernicus) | no (per anno) |
| strade, acqua, edifici | OpenStreetMap, estratti di Geofabrik | — | ODbL | **ogni giorno** |
| il mare | poligoni di osmdata.openstreetmap.de | — | ODbL | **ogni giorno** |
| vegetazione, materiali | ESA WorldCover 2021 v200 | 10 m | CC BY 4.0 | no |

Chi ha dati migliori li passa: `--dem` (TINITALY a 10 m, DTED) e
`--imagery-input` (le ortofoto regionali). Il resto non cambia.

## 3. I profili

| Profilo | Area | Perché |
|---|---|---|
| `esempio` | Golfo di Napoli, ~35 x 21 km | tutti gli strati in poco spazio: mare, Vesuvio, città densa, porto, aeroporto, campi Flegrei. ~2,8 GB scaricati, poche decine di MB di strati |
| `torino` | Torino e Caselle | l'area delle prove già fatte, fino all'aeroporto; senza mare |
| `nord-ovest`, `nord-est`, `centro`, `sud`, `sicilia`, `sardegna` | le regioni degli estratti di Geofabrik | un pezzo d'Italia alla volta |
| `italia` | tutta | giorni di lavoro |

Oppure `--bbox OVEST SUD EST NORD --osm-area REGIONE`.

Nei riquadri finiscono anche pezzi di Francia, Svizzera, Austria, Slovenia,
Corsica, Malta: lì ci sono terreno e ortofoto ma non strade ed edifici
(gli estratti italiani si fermano al confine).

## 4. Due fasi

`geoworld database <profilo> --phase scarica|costruisci|tutto`, e due bat
(`scarica-database.bat`, `costruisci-database.bat`) che ricordano l'ultimo
profilo e, dopo averlo chiesto, non chiedono più niente.

### 4.1 Scaricare (o riscaricare quello che è cambiato)

Gli scaricati stanno in `Pipeline\dati`, **condivisi fra i database** (lo
stesso estratto serve a `torino` e a `nord-ovest`; le tile del DEM sono per
grado e si scelgono per area). Ogni volta si rifanno tutti gli stadi di
download, ma ognuno fa solo quello che serve:

- **DEM e WorldCover** non cambiano: un file presente (della dimensione giusta,
  per il DEM) non si tocca;
- **le scene Sentinel-2** di un anno non cambiano: la cartella è per profilo,
  anno e mesi (`sentinel\esempio_2024_m6-7-8`), e se c'è il file dell'ordine il
  lavoro è fatto. Un anno diverso è un'altra cartella, e un altro strato;
- **OpenStreetMap e il mare** cambiano ogni giorno. Accanto al file,
  `<file>.info.json` ricorda le intestazioni HTTP dello scaricamento (ETag,
  Last-Modified, lunghezza); la volta dopo si chiede al server (HEAD) e se dice
  le stesse cose il file è quello. Un file senza (scaricato a mano) si confronta
  con la data del server. Senza rete, o con `--no-update`, si tiene quello che
  c'è. Un pezzo scaricato (`.part`) di una versione vecchia si butta invece di
  continuarlo (attaccherebbe i byte di due file diversi).

### 4.2 Costruire (o ricostruire quello che è cambiato)

Ogni strato ricorda in `stato.json` l'**impronta dei suoi ingressi**: i file
che usa (nome, dimensione, versione), le opzioni, e la generazione degli
strati su cui si appoggia. La versione di un file scaricato è quella del
server (ETag o Last-Modified, dal `<file>.info.json`), **non la data del file**:
copiato con una chiavetta su un'altra macchina il file ha un'altra data, ma è
lo stesso (sezione 4.4). Per i file tuoi (`--dem`, `--imagery-input`) il
server non c'è, e la versione è la data. Al giro dopo:

| Impronta | Lo strato era finito? | Cosa si fa |
|---|---|---|
| uguale | sì | si salta |
| uguale | no (interrotto) | si riprende (i comandi sono riavviabili) |
| diversa, o `--redo` | — | si cancella la cartella dello strato e si rifà **da capo** |

Da capo perché non tutti i comandi si accorgono da soli che il file d'ingresso
è cambiato (strade e acqua sì, edifici, vegetazione e ortofoto no), e perché un
estratto nuovo può cambiare qualunque tile.

Le dipendenze:

```
DEM ─────────► terreno ──┬──► acqua ◄── OSM, mare
                         ├──► vegetazione ◄── WorldCover
                         ├──► edifici ◄── OSM
                         └──► materiali ◄── WorldCover, acqua, strade, edifici
OSM ─────────► strade ──────► materiali
Sentinel-2 ──► ortofoto
```

Un OpenStreetMap nuovo rifà strade, acqua, edifici e materiali, non il
terreno, le ortofoto, la vegetazione. Un DEM nuovo rifà tutto quello che sta sul
terreno. La generazione è un contatore che cresce a ogni strato finito (non
l'ora, che a due rifacimenti nello stesso secondo darebbe lo stesso numero).

La costruzione non scarica: se manca un dato si ferma e dice di lanciare la
fase `scarica`.

### 4.3 In parallelo

Gli stadi che non si aspettano girano **insieme** (`--parallel`, di serie 3),
ognuno in un processo suo con il suo registro (`log_<stadio>.txt` nella
cartella del database; a schermo, ogni minuto, una riga con chi sta girando e
l'ultima cosa che ha detto):

```
scarica:     dem   osm   mare   worldcover   immagini        (nessuno aspetta nessuno)
costruisci:  terreno   ortofoto   strade                     (subito)
             acqua   vegetazione   edifici                   (appena c'e' il terreno)
             materiali                                       (dopo terreno, acqua, strade, edifici)
             verifica, manifest                              (alla fine)
```

I processori (`--jobs`, di serie tutti) si dividono fra gli stadi che partono
insieme; ogni stadio li usa anche al suo interno (il taglio delle tile, i
blocchi dei materiali). Se uno stadio fallisce, gli altri vanno avanti, tranne
quelli che si appoggiano su di lui; rilanciando si rifà solo quello che manca.
Lo stato (`stato.json`) lo scrive solo il processo principale. Con poca RAM e
aree grandi (l'Italia: edifici e acqua leggono tutti e due l'estratto intero)
meglio `--parallel 2`; `--parallel 1` è il modo di prima, uno alla volta e
tutto a schermo.

### 4.4 Il piano

Prima di tutto, sempre: l'area, cosa si scarica e quanto pesa (stime: le
dimensioni vere le dicono i server durante lo scaricamento), quanto disco
servirà, controllato sulla cartella dei dati e su quella del database (anche
su dischi diversi). `--dry-run` si ferma lì.

### 4.5 Il terreno solo dell'area

Le tile del Copernicus sono quadrati di un grado: per i 35 x 21 km
dell'esempio, il quadrato intero sarebbe 9000 km². Il comando `build` ha ora
`--bbox` (ritaglia l'area dei sorgenti), e tutti gli strati ricevono lo stesso
riquadro.

### 4.4 Tre macchine

Scaricare (rete) e costruire (processori, ore) possono stare su macchine
diverse, con una chiavetta in mezzo: `geoworld trasferisci` porta progetto,
ambiente Python pronto, un kit per rifarlo senza rete e i dati; la fase
`costruisci` non chiede niente alla rete (neanche il piano); `geoworld
pacchetto-unreal` prepara il progetto con il database e `DatabaseOnStart`
relativo. Le scelte (copia incrementale che non cancella, specchio per
l'ambiente, kit con `--explicit`, perché non un branch) sono in
`docs/tre-macchine.md`.

## 5. I materiali (i sensori)

### 5.1 Perché uno strato a parte

L'ortofoto dice il colore alla luce del giorno. Un sensore vuole sapere **di
che cosa** è fatto il suolo: all'infrarosso termico di notte la strada è calda
(ha preso il sole) e il prato freddo, il tetto di lamiera freddissimo (riflette
il cielo), il fiume tiepido; nel vicino infrarosso dei visori notturni gli
alberi sono chiari; al radar le città brillano e l'acqua calma è nera.

### 5.2 Da dove viene

Dal database stesso, nell'ordine (chi viene dopo copre):

1. WorldCover → bosco, arbusti, prato, campi, costruito, suolo nudo, neve,
   acqua, zone umide, muschi;
2. il **terreno**: il suolo nudo con più di 30 gradi di pendenza, o sopra i
   2200 m, è roccia;
3. l'**acqua** del database (la stessa riva che si disegna): mare e acque
   interne (dove ci sono tutti e due, è mare l'acqua al livello del geoide);
   l'acqua di WorldCover attaccata al mare (porti, battigia) è mare; il suolo
   nudo a meno di 150 m dal mare e sotto i 60 m (ellissoidici) è sabbia;
4. le **strade**: asfalto, cemento (zone pedonali), sterrato, massicciata delle
   ferrovie, piste (d'erba se sterrate); le gallerie e i sentieri no; larghe
   quanto dice la tile vettoriale;
5. gli **edifici**: tegole, tetto piano, lamiera, dalla classe e dalla forma
   (un capannone è di lamiera anche se piano); i cortili restano quello che
   c'era sotto.

È la **correlazione** fra i canali che un simulatore chiede: il sensore vede
la stessa costa, le stesse strade, gli stessi palazzi dell'occhio.

### 5.3 Le proprietà

Ventuno materiali, ognuno con emissività (8-14 µm), albedo, riflettanza a
~850 nm, conducibilità, densità, calore specifico, spessore dello strato che
scalda, evaporazione, retrodiffusione radar (banda X). Valori tipici di
letteratura, arrotondati: danno il comportamento giusto RISPETTO agli altri, e
vanno tarati con un sensore vero (la lamiera, per esempio, va da 0,1 di
emissività nuova a 0,9 verniciata; qui 0,35). Stanno in
`Pipeline/geoworld/matclasses.py` e in `GeoTiles/Public/Tiles/MaterialClasses.h`,
e un test controlla che dicano gli stessi numeri.

### 5.4 Il formato e la piramide bucata

Tile `.gmt` di 256 x 256 byte (un materiale per pixel, zlib), dal livello 14
(pixel da ~4,7 m: le strade si vedono) all'8 (~80 km). I livelli si fanno dal
più fine, 2 x 2 → 1 con il materiale più frequente (a parità, quello che un
sensore nota di più: acqua, asfalto, lamiera...). **Una tile uniforme non si
scrive**: nella madre il suo quarto ha lo stesso materiale (il più frequente di
quattro pixel uguali è quello). Il runtime prende la tile più fine che c'è
sopra il punto (`FMaterialPyramid::FindFinest`); se è uniforme, l'indice dice
già il materiale. Il mare aperto costa poche decine di tile.

Si costruisce a blocchi (le tile del livello 10, ~20 km: WorldCover letto in
una volta), in parallelo (`--jobs`), riavviabile a blocchi.

### 5.5 Che cosa manca

L'uso in Unreal: un subsystem che carica le tile attorno alla camera, un
modello termico per materiale (il bilancio del calore della superficie, con il
sole, il cielo, il vento e l'evaporazione: le proprietà ci sono già) e le
viste dei sensori (infrarosso con guadagno e livello, visori notturni con il
rumore e gli aloni). È il passo dopo.

## 6. In Unreal

`geo.Database.Open "<cartella>"` legge `database.json` e apre ogni strato con il
suo comando di sempre, nell'ordine: `geo.Terrain.Demo` (che porta anche la
camera a 6 km sopra il centro), `geo.Imagery.Open`, `geo.Roads.Open`,
`geo.Water.Open`, `geo.Vegetation.Open`, `geo.Buildings.Open`. I materiali si
annunciano ("pronti, Unreal non li usa ancora"). `geo.Database.Info` dice cosa
c'è. Project Settings → Plugins → GeoWorld → **Database On Start** apre un
database all'inizio di ogni Play.

## 7. Le stime

| | per 1000 km² |
|---|---|
| terreno | ~4 MB |
| ortofoto | ~9 MB |
| strade | ~3 MB |
| acqua | ~1,5 MB |
| vegetazione | ~2,5 MB |
| edifici | ~6 MB (molto di più in città) |
| materiali | ~9 MB |
| intermedi | ~25 MB |

Scaricati: una tile del DEM ~25 MB, un file WorldCover ~120 MB, una scena
Sentinel-2 ~240 MB (tre per quadrato, ne resta una), il mare 850 MB, gli
estratti OSM da 230 MB (isole) a 2 GB (Italia). Sono ordini di grandezza.

## 8. Rischi

- Scritto senza GDAL e senza rete: la lettura di WorldCover per i materiali e il
  `--bbox` del terreno si provano solo da te (c'è un test che gira dove GDAL
  c'è).
- Un server che non dà né ETag né Last-Modified: il file presente si tiene.
- Geofabrik aggiorna ogni giorno: riscaricare l'Italia ogni volta sono 2 GB; si
  può saltare con `--no-update`.
