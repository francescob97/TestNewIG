# GeoWorld

Motore di terreno geospaziale WGS84 per Unreal Engine 5.8, scritto da zero.
Nessun plugin di terzi, nessun Cesium, nessun Landscape di Unreal.
Primo target: l'Italia.

Il progetto `TestNewIG` e' un guscio vuoto: tutto il codice vive in
`Plugins/GeoWorld`.

## Moduli

| Modulo | Tipo | Contenuto |
|---|---|---|
| `GeoCore` | Runtime | Geodesia, georeferenziazione, origin rebasing |
| `GeoTiles` | Runtime | Formato tile, loader asincrono, cache LRU, ortofoto *(Fasi 2/3/6)* |
| `GeoRender` | Runtime | Quadtree, LOD, mesh, terreno, drappeggio, strade, acqua, vento, pioggia e neve, fulmini, nuvole *(Fasi 4/5/6/8/9)* |
| `GeoEntities` | Runtime | Entità da fuori: stato canonico, frame, estrapolazione, registro, memoria condivisa, attori; i modelli dai file (OpenFlight, OBJ, glTF) con le parti mobili e le animazioni *(Fase 7)* |
| `GeoWorldEditor` | Editor | I materiali costruiti da codice (`geo.Imagery.CreateMaterial`) |

`GeoCore` e' diviso in due strati fisicamente separati:

* `Public/Geo`, `Private/Geo` — **C++ puro**, zero include di Unreal. Compilabile
  e testabile senza il motore.
* `Public/Georeference`, `Private/Georeference` — il ponte verso `FVector`, `FQuat`, i
  subsystem e i componenti.

## Stato

- [x] **Fase 1** — geodesia, georeferenziazione, origin rebasing, test
      *(nota: resta aperta la issue #1 sul jitter, vedi `docs/issues-aperte.md`)*
- [x] **Fase 2** — pipeline dati offline (Python + GDAL, TINITALY -> piramide di tile)
- [x] **Fase 3** — loader asincrono, cache LRU, lettura dataset *(mai compilata in UE)*
- [x] **Fase 4** — quadtree, selezione LOD, culling *(mai compilata in UE)*
- [x] **Fase 5** — generazione mesh, gonne, terreno a schermo *(mai compilata in UE)*
- [x] **Fase 6** — ortofoto drappeggiate *(mai compilata in UE)*
- [~] **Fase 7, primo pezzo: le entità dalla memoria condivisa** — lo stato
      canonico (ECEF, quaternione dal corpo), le tre trappole delle convenzioni
      (NED/NEU, angoli CIGI e DIS, assi del corpo) in un file solo, l'estrapolazione
      dei nove algoritmi di DIS con il rientro morbido, l'ora di DIS e l'orologio
      della simulazione, il registro separato dagli attori, la tabella dei modelli;
      la memoria condivisa con un seqlock e un generatore finto in Python
      (`geoworld demo-entities`: aerei, elicottero, auto sopra Torino), il modulo
      `GeoEntities` (`geo.Entities.*`) *(`docs/fase7-design.md`, sezione 13; prova:
      `docs/fase7-verifica.md`, per chi impara: `docs/manuale/20-entita.md`)*.
      **I modelli dai file, primo pezzo (M1)**: OpenFlight (gerarchia, DOF,
      switch, LOD, sequenze, istanze, riferimenti esterni, texture SGI) e OBJ,
      letti da una cartella anche fuori dal progetto, su un thread di lavoro;
      il rig (un punto solo per assi, mano, unità, UV); in Unreal mesh,
      texture e materiali condivisi, un attore con le parti che si muovono
      (`geo.Entities.Dof`, `geo.Entities.Switch`); `geomodel_info` per guardare
      dentro i propri modelli *(`docs/modelli-design.md`, sezione 12; prova:
      `docs/modelli-verifica.md`; per chi impara: `docs/manuale/21-modelli.md`)*.
      **Il secondo pezzo (M2)**: glTF 2.0 (`.gltf`, `.glb`, texture dentro il
      file, materiali PBR, scheletri nella posa di riposo, luci), le animazioni
      dei file (curve a gradino, lineari, cubiche; `geo.Entities.Animation`,
      `anim` nella tabella), e `geoworld convert-models` (`.ive` con osgconv,
      `.fbx`/`.blend`/`.dae`... con FBX2glTF o Blender); provato anche con un
      carro fatto in Blender *(`docs/modelli-design.md`, sezione 13)*.
      **Il terzo pezzo (M3)**: le articolazioni. Un descrittore per modello
      (`<modello>.geoworld.json`, o automatico dai nomi) dice chi muove le
      parti: i parametri articolati di DIS (classe + metrica, anche le
      velocita'), le parti di CIGI, regole (rotori, ruote, sterzo), curve
      (il carrello, il rinculo), sequenze di OpenFlight che girano, cavi a
      catenaria, stazioni con i carichi; `geo.Entities.Articulate`,
      `geo.Entities.Curve`, `geo.Entities.Store` *(`docs/modelli-design.md`,
      sezione 14)*.
      **Il quarto pezzo (M4)**: la termica per i sensori IR. Poche zone per
      entita' (scafo, motore, scarico, ruote...; dal descrittore o di serie per
      dominio), il bilancio di sole, cielo, aria, motore e conduzione con
      Eulero implicito, il termostato e le zone fisse, il meteo e il cielo
      come ingressi; i falsi colori (`geo.Entities.ThermalView`),
      `geo.Entities.Thermal`, `geo.Entities.Engine` *(`docs/modelli-design.md`,
      sezione 15)*.
      **Il quinto pezzo (M5)**: collisioni e interrogazioni. Scatole e capsule
      per parte (dal descrittore o da sole) che seguono le parti, gli assi
      separatori, la griglia, gli eventi con l'energia (`OnEntityCollision`
      per i Blueprint); la quota del terreno (HOT), l'altezza sopra il terreno
      (HAT), la linea di vista contro il terreno disegnato e le entita'
      (`geo.Entities.LOS`) *(`docs/modelli-design.md`, sezione 16)*.
      **Il sesto pezzo (M6)**: il danno. Il peggiore fra il protocollo e gli
      urti; la salute per parte; lo switch del danno, il materiale annerito,
      fumo e fuoco (sbuffi traslucidi, `M_GeoEffect`), le parti che volano
      via e rimbalzano, il calore dell'incendio nella termica;
      `geo.Entities.Damage` *(`docs/modelli-design.md`, sezione 17)*.
      **Il settimo pezzo (M7)**: le luci delle entita' (navigazione,
      anticollisione, fari, punti luce; dal protocollo o di notte) con la
      dimensione minima in pixel, il puntino da lontano, l'assetto sul terreno
      (quattro punti) e sulle onde, scarico, polvere, scie di condensazione e
      delle navi *(`docs/modelli-design.md`, sezione 18)*.
      **CIGI 3.3**: GeoWorld fa da generatore di immagini. I pacchetti letti e
      scritti nei due ordini dei byte (provati anche contro una seconda
      scrittura in Python: stessi byte), le entita' con le quote sul mare, le
      rate e l'estrapolazione permessa, madri e figlie, le parti e i
      componenti; il cielo e il meteo dell'host; la camera nella vista CIGI
      (in cabina, senza tremolio); HAT/HOT, linee di vista, segmenti di
      collisione e Start of Frame; un host finto (`geoworld demo-cigi`);
      `geo.Cigi.*` *(`docs/cigi-design.md`, prova: `docs/cigi-verifica.md`,
      per chi impara: `docs/manuale/22-cigi.md`)*.
      **DIS**: le Entity State (e gli Update di DIS 7) dai simulatori della
      rete, con gli angoli rispetto a ECEF, le parti in radianti, l'accele-
      razione degli algoritmi nel corpo riportata nel mondo, un orologio per
      ogni simulatore, il battito e i 12 s; spari e detonazioni come eventi
      (delegati, segni a schermo); la camera pubblicata solo quando chi ascolta
      sbaglierebbe troppo. Le PDU sono uguali byte per byte a quelle di
      open-dis; una rete finta (`geoworld demo-dis`); `geo.Dis.*`
      *(`docs/dis-design.md`, prova: `docs/dis-verifica.md`, per chi impara:
      `docs/manuale/23-dis.md`)*.
      **HLA (RPR-FOM 2.0)**: il modulo opzionale `GeoHla`, che si compila
      sempre e parla con un RTI solo se lo trova (`GEOWORLD_HLA_RTI`); la
      codifica di IEEE 1516.2 con gli allineamenti e l'RPR-FOM nello strato
      puro (gli attributi a pezzi, le interazioni, la pubblicazione con le
      soglie di DIS); il federato evocato su un thread suo; `geo.Hla.*`. Senza
      RTI: un gateway DIS-HLA e `geo.Dis.Listen`. *Scritto senza un RTI: la
      prima federazione vera e' la prova (`docs/hla-design.md`, prova:
      `docs/hla-verifica.md`, per chi impara: `docs/manuale/24-hla.md`)*.
- [x] **Viste multiple** — più camere in una macchina: canali affiancati che
      combaciano (`geo.Views.Channels 3 180 40`), frustum fuori asse con la
      matrice di Unreal (Z invertita), lo specchietto (immagine girata), una
      vista da un punto fisso, una finestra per vista (senza bordi per un
      proiettore), l'esposizione comune; le viste di CIGI diverse dalla camera
      in finestre loro (`geo.Cigi.ViewWindows`); il terreno scelto per tutte le
      viste insieme (vince la più esigente) *(`docs/viste-design.md`, prova:
      `docs/viste-verifica.md`, per chi impara: `docs/manuale/25-viste.md`)*.
- [x] **Il database in due bat** — `scarica-database.bat` (i dati liberi: DEM
      Copernicus, Sentinel-2 senza nuvole, OpenStreetMap, il mare, WorldCover;
      rilanciato riscarica solo quello che è cambiato sul server) e
      `costruisci-database.bat` (terreno, ortofoto, strade, acqua, vegetazione,
      edifici, materiali; rilanciato rifà solo gli strati i cui dati sono
      cambiati, con chi ci si appoggia). Profili: `esempio` (Golfo di Napoli),
      `torino`, le regioni, `italia`, o un riquadro. In Unreal
      `geo.Database.Open` (o Database On Start). Lo strato nuovo dei
      **materiali** per i sensori: asfalto, tetti, acqua, roccia, sabbia... con
      emissività, vicino infrarosso, inerzia termica, radar, ricavati dal
      database stesso *(`docs/database-design.md`, prova:
      `docs/database-verifica.md`, per chi impara: `docs/manuale/26-database.md`)*.
      Poi i sensori in Unreal, e le istanze sincronizzate (più macchine)
- [x] **Tre macchine** — scaricare su una macchina con internet, costruire su
      una potente **senza rete**, Unreal lì o su una terza, con una chiavetta in
      mezzo: `trasferisci.bat` (progetto, ambiente Python pronto, un kit per
      rifarlo senza rete, i dati; solo quello che è cambiato, nelle due
      direzioni), `pacchetto-unreal.bat` (il progetto, i Binaries e il database,
      che al Play si apre da solo: `DatabaseOnStart=Database/<profilo>`,
      relativo al progetto) *(`docs/tre-macchine.md`)*
- [x] **Fase 8** — strade, ferrovie e piste da OpenStreetMap, dipinte da lontano e
      **3D da vicino** *(`docs/fase8-design.md`, prova: `docs/fase8-verifica.md`,
      strade 3D, transizioni morbide del terreno e flash: `docs/strade-3d.md`)*
- [x] **Fase 9** — acqua: mare (anche aperto, lontano dalla costa), laghi, fiumi,
      con le onde dal vento; stampe della posizione a destra *(`docs/fase9-design.md`,
      prova: `docs/fase9-verifica.md`, per chi impara: `docs/manuale/13-acqua.md`)*
- [x] **Vento** — simulazione: strato limite, rugosità, rilievi, raffiche che
      viaggiano, venti in quota; primo pezzo del meteo della Fase 12
      *(`docs/vento-design.md`, prova: `docs/vento-verifica.md`, per chi impara:
      `docs/manuale/14-vento.md`)*
- [x] **Pioggia, neve, grandine** — rovesci che viaggiano con il vento in quota,
      pioggia in valle e neve in montagna (zero termico e quota neve), grandine
      nei nuclei dei temporali; particelle attorno alla camera, suolo bagnato e
      innevato, visibilità con la nebbia; fulmini con il tuono sintetizzato;
      nuvole volumetriche (cumuli e nubi di pioggia sopra i rovesci);
      ghiaccio sul suolo (bagnato che gela, gelicidio) e grandine posata in
      strisce sotto i temporali
      *(`docs/meteo-design.md`, prova:
      `docs/meteo-verifica.md`, per chi impara: `docs/manuale/15-meteo.md`)*
- [x] **Fase 10 — edifici e monumenti** — le sagome di OpenStreetMap estruse
      a runtime attorno alla camera, con altezze, piani, tetti (a falde, a
      padiglione, a piramide, a cupola) e colori dai tag o stimati dalla
      classe; cortili e parti (`building:part`); finestre e marcapiani
      disegnati dal materiale, neve sui tetti; i **monumenti** da una
      libreria in Project Settings (id Wikidata o OSM → un modello, anche
      Nanite) al posto delle loro sagome *(`docs/edifici-design.md`, prova:
      `docs/edifici-verifica.md`, per chi impara: `docs/manuale/17-edifici.md`)*
- [x] **Fase 11, primo pezzo: le piante** — alberi e arbusti dove dice ESA
      WorldCover (10 m, letto dalla rete solo per la tua area), latifoglie,
      conifere, pini domestici e arbusti scelti dalla quota, fino al limite del
      bosco; modelli **Nanite** da una libreria in Project Settings (di default
      cotti da `geo.Vegetation.CreateModels`, o modelli tuoi), istanziati in celle attorno alla camera,
      appoggiate sul terreno disegnato; piu' rade da lontano, mosse dal vento,
      imbiancate dalla neve *(`docs/vegetazione-design.md`, prova:
      `docs/vegetazione-verifica.md`, per chi impara:
      `docs/manuale/16-vegetazione.md`)*. Gli animali verranno dopo.
- [x] **Fase 12, primo pezzo: il giorno e la notte** — il sole e la luna
      all'ora giusta per il luogo e la data (gli algoritmi di Meeus, provati
      sugli esempi del libro e sull'eclisse del 2024), l'ora legale, il tempo
      che corre alla velocità scelta; il sole del livello che gira (le ombre
      con lui), la luna con la luce della sua fase, la notte scura ma
      leggibile, stelle e Via Lattea che girano col cielo, la luna con le
      fasi, le finestre degli edifici accese la sera *(`docs/cielo-design.md`,
      prova: `docs/cielo-verifica.md`, per chi impara: `docs/manuale/18-cielo.md`)*
- [x] **Fase 12, secondo pezzo: le brezze** — i venti che fa il sole, dentro
      il campo del vento: brezza di mare il pomeriggio e di terra la notte
      (dove c'e' acqua entro una ventina di km), il vento che sale sui pendii
      al sole e scende di notte, quello di valle; ognuna con il suo ritardo,
      il suo profilo e la corrente di ritorno in quota, spente dal vento forte
      e dalle nuvole *(`docs/vento-design.md` 2.6, prova:
      `docs/vento-verifica.md` 5b, per chi impara: `docs/manuale/14-vento.md` 14.6)*
- [x] **Fase 12, terzo pezzo: i lampioni** — lungo le strade che ci sono gia':
      il tag `lit` di OSM se c'e', se no la classe e quanto e' abitato attorno
      (la rete di strade di casa); a passo fisso, sul marciapiede, mai su
      un'altra carreggiata; accesi da una fotocellula per circuito dopo il
      tramonto (prima con il cielo coperto), il flusso ridotto nel cuore della
      notte; sodio o LED per comune. A schermo i punti luce fino a 8 km, i pali
      fino a 700 m, 48 luci vere sui piu' vicini *(`docs/lampioni-design.md`,
      prova: `docs/lampioni-verifica.md`, per chi impara: `docs/manuale/19-lampioni.md`)*
- [x] **Fase 12, quarto pezzo: le stelle vere e i pianeti** — le 9.110 stelle
      del catalogo di Yale (`geoworld build-stars`, dominio pubblico) al posto
      di quelle finte, portate alla data dalla precessione, con il loro colore
      e la magnitudine limite del crepuscolo e della luna; Mercurio, Venere,
      Marte, Giove e Saturno dagli elementi orbitali del JPL, con la loro
      magnitudine (gli anelli di Saturno compresi); `geo.Sky.LookAt venere`
      *(`docs/cielo-design.md` 5.6, prova: `docs/cielo-verifica.md` 3b, per
      chi impara: `docs/manuale/18-cielo.md` 18.7)*
      *(il perché di quest'ordine: `docs/fase8-design.md`, sezione 0)*

## Formato dei dati

| | |
|---|---|
| Tiling | geografico WGS84, livello 0 = 2x1, livello L = 2^(L+1) x 2^L |
| Tile | 129x129 post float32, registrati sui nodi (1 post di overlap condiviso) |
| Percorso | `<root>/<level>/<x>/<y>.ght` (+ header di 32 byte) |
| Indice | `<root>/<level>/index.bin`, record di 16 byte per tile con min/max |
| Manifest | `<root>/manifest.json`, metadati globali |
| Quote | **ellissoidiche** WGS84 (ortometriche del sorgente + ondulazione del geoide) |
| Ortofoto | piramide **separata**, stesso tiling; 256x256 pixel registrati sulle AREE (nessuna sovrapposizione), payload JPEG |
| Strade | tile **vettoriali** `.gvt`, stesso tiling, livelli 10..13; linee in int16 locali (extent 16384, buffer 1/8), disegnate a runtime |
| Vegetazione | tile `.gvg` a UN livello (13: 2,4 km, 256x256 pixel da ~10 m): la classe della copertura del suolo (bosco, arbusti, prato, campi, costruito, ...) per pixel, zlib; solo dove cresce qualcosa |
| Edifici | tile `.gbd` a UN livello (15: ~600 m): le sagome di OSM (contorno e cortili, vertici int16) con classe, altezze, tetto, colori, id OSM e Wikidata, zlib; solo dove c'e' almeno un edificio |
| Acqua | tile `.gwa`, una per tile di terreno: superficie e fondale sui 129x129 post, raster 256x256 (distanza dalla riva, onde, corrente), zlib; piu' il geoide e il mare aperto (`opensea.bin`: le tile senza terreno tutte in mare, e il fondale) |

Dettagli e motivazioni in `docs/fase2-design.md`.

## Convenzioni fissate

| | |
|---|---|
| Ellissoide | WGS84 (`a = 6378137`, `1/f = 298.257223563`) |
| Angoli | radianti internamente, gradi solo al confine |
| Lunghezze | metri in `double` ovunque tranne il confine con Unreal |
| Unita' Unreal | 1 uu = 1 cm, conversione in **un solo punto** (`GeoUnits.h` + `FGeoreference`) |
| Assi | North -> +X, East -> +Y, Up -> +Z (yaw di Unreal = azimuth della bussola) |
| Quote | ellissoidiche, **non** ortometriche |

## Verifica rapida (senza Unreal, gira ovunque)

```bash
cmake -S Plugins/GeoWorld/Tools/StandaloneTests -B build
cmake --build build
./build/geocore_tests        # 51 test  -- geodesia, rebasing, formato delle stampe (lat, lon, quota, vento, meteo)
./build/geotiles_tests       # 22 test  -- formato tile, cache (piu' quelli su un dataset vero)
./build/geoquadtree_tests    # 86 test  -- LOD, culling, orizzonte, residenza
./build/geomesh_tests        # 41 test  -- mesh, gonne, giunzioni, passo, geomorphing
./build/geoimagery_tests     # 52 test  -- drappeggio, formato immagine, mipmap
./build/georoads_tests       # 135 test -- strade: formato .gvt, larghezze misurate, ritagli, strade 3D, marciapiedi e incroci, lampioni
./build/geowater_tests Plugins/GeoWorld/Source/GeoTiles/TestData/water_fixture.gwa
                             # 71 test  -- acqua: formato .gwa, scavo, mesh, onde dal vento, texture, il Po vero, mare aperto
./build/geoweather_tests     # 109 test -- vento (strato limite, rugosita', rilievi, raffiche, brezze), precipitazione (quota neve, rovesci, visibilita', suolo, particelle), fulmini e tuono, nuvole e suolo (gli shader compilati come C++), ghiaccio, grandine posata
./build/geovegetation_tests Plugins/GeoWorld/Source/GeoTiles/TestData/vegetation_fixture.gvg
                             # 34 test  -- vegetazione: formato .gvg, griglia, chi cresce dove, forme (anche Nanite), materiale (colore, neve, vento), celle e bande
./build/geobuildings_tests Plugins/GeoWorld/Source/GeoTiles/TestData/buildings_fixture.gbd
                             # 26 test  -- edifici: formato .gbd, triangolazione con i cortili, muri e tetti, una tile intera, monumenti (anche a parti), materiale (finestre, neve, bagnato, finestre accese di notte)
./build/geosky_tests         # 60 test  -- cielo: giorni giuliani, tempo siderale, ora legale, sole e luna (gli esempi di Meeus, l'eclisse del 2024), levate e tramonti, luce del giorno e della notte, stelle e luna (lo shader compilato come C++), le stelle vere (catalogo, precessione), i pianeti, lo shader delle stelle
./build/geoentities_tests Plugins/GeoWorld/Source/GeoTiles/TestData/entities_fixture.bin
                             # 97 test  -- entita': quaternione, NED/NEU, angoli CIGI e DIS, assi del corpo e dell'attore, estrapolazione e rientro, l'ora di DIS, il registro, i modelli, la memoria condivisa (due thread veri), la fixture di Python estrapolata
./build/geomodels_tests      # 48 test  -- modelli: matrici e assi dei formati, immagini SGI, ricerca delle texture, OBJ con MTL, OpenFlight (un carro scritto byte per byte: DOF, switch, LOD, sequenza, mesh, istanze, riferimento esterno), il rig (triangoli girati, UV, gli angoli dei DOF), i formati da convertire, le regole 'file'
./build/geogltf_tests Plugins/GeoWorld/Source/GeoTiles/TestData/blender_tank.glb
                             # 50 test  -- glTF: JSON, quaternioni e curve, .gltf e .glb costruiti byte per byte (assi, UV, colori lineari, PBR, texture dentro il file, animazioni, scheletro, interi quantizzati, strisce, sparse), i file sbagliati, un .glb scritto da Blender
./build/geoarticulation_tests Plugins/GeoWorld/Source/GeoTiles/TestData/blender_tank.glb Plugins/GeoWorld/Source/GeoTiles/TestData/blender_tank.geoworld.json
                             # 48 test  -- articolazioni: convenzioni DIS/OpenFlight, DOF e parti tenute, velocita' integrate, rotori/ruote/sterzo, curve, sequenze, catenaria, attacchi e cavi, il descrittore (letto, sbagliato, automatico), il registro, il descrittore d'esempio sul carro di Blender
./build/geocollision_tests   # 43 test  -- collisioni: scatole e capsule a coppie (anche mille a caso contro la forza bruta), segmenti, forme del modello che seguono le parti, griglia, energia, eventi; il terreno (HAT, segmenti, normale, la collina che toglie la vista)
./build/geodamage_tests      # 30 test  -- danno: switch e annerito, salute e livelli, urti, protocollo, fumo e fuoco e la durata dell'incendio; gli sbuffi; i detriti che rimbalzano
./build/geovisibility_tests  # 22 test  -- luci (di serie, lampeggi, descrittore, punti luce), pixel da lontano, assetto da quattro punti, scie, effetti del moto
./build/geothermal_tests     # 46 test  -- termica: sole, cielo, suolo, convezione, recupero; il passo implicito (stazionario, stabilita', bilancio); vernice al sole, notte serena, motore e termostato, vento, pennacchio, nave, aereo; il descrittore, le zone delle parti, i falsi colori
./build/geomodel_info <modello> [cartella]   # cosa c'e' dentro un .flt, .obj, .gltf, .glb, senza Unreal

./Plugins/GeoWorld/Tools/CheckSourceDiscipline.sh
python3 Plugins/GeoWorld/Tools/CheckShadowedParameters.py
python3 Plugins/GeoWorld/Tools/CheckModuleExports.py
python3 Plugins/GeoWorld/Tools/CheckUnityCollisions.py
python3 Plugins/GeoWorld/Tools/CheckEngineMacroNames.py
python3 Plugins/GeoWorld/Tools/CheckOwnApiCalls.py
```

I controlli statici esistono perche' qui non c'e' Unreal: intercettano in locale
le classi di errore di compilazione gia' incontrate su Windows -- shadowing,
simboli non esportati fra moduli, tipi di comando console inesistenti,
la build unity (nomi che si scontrano, globali nascosti, include che arrivano
da un altro file), metodi inesistenti chiamati sulle nostre classi, nomi che in
Unreal sono macro (`PI`).

1294 test C++ in totale (24 eseguibili), piu' 358 test Python della pipeline.

**Dopo la prima prova su Torino** (materiale, scene Sentinel, prestazioni): `docs/prova-torino.md`.
**Dopo la seconda** (troppi triangoli, RAM): `docs/prova-torino-2.md`.

## Pipeline dati

Niente da installare: `Pipeline\geoworld.bat` (Windows) o `Pipeline/geoworld.sh`
(Linux, macOS) la prima volta prepara da solo un ambiente privato con GDAL,
PROJ e il resto, in `Pipeline/ambiente/`; le volte dopo parte subito.
`geoworld <comando>` e' `python run.py <comando>` con l'ambiente giusto.

```bat
cd Pipeline
geoworld check-env                            :: diagnosi: GDAL, PROJ, griglie
geoworld fetch --area test -o dati/copernicus :: scarica un DEM libero
geoworld build -i "dati/copernicus/*.tif" -o dataset/test
geoworld verify -o dataset/test
costruisci-dted                                :: i tuoi DTED (.dt2): chiede la cartella, fa tutto

:: ortofoto (Fase 6): stessa struttura, dataset separato
geoworld fetch-imagery --area roma -o dati/sentinel
geoworld build-imagery -i @dati/sentinel/ordine_scene.txt -o dataset/ortofoto
geoworld verify-imagery -o dataset/ortofoto

:: tutta Italia: quote 30 m e ortofoto (96 scene, ~25 GB: prima guarda il --dry-run)
geoworld fetch --area italia -o dati/copernicus_italia
geoworld fetch-imagery --area italia -o dati/sentinel_italia --dry-run

:: acqua (Fase 9): i poligoni del mare una volta, poi OSM + terreno
geoworld fetch-water -o dati/acqua
geoworld build-water --osm dati/osm/nord-ovest-latest.osm.pbf --sea dati/acqua/water-polygons-split-4326.zip --terrain dataset/terreno -o dataset/acqua
geoworld verify-water -o dataset/acqua

:: vegetazione: la copertura del suolo di ESA WorldCover sull'area del terreno (dalla rete, a pezzi)
costruisci-vegetazione                         :: chiede il dataset del terreno, fa tutto
geoworld build-vegetation --terrain dataset/terreno -o dataset/vegetazione
geoworld verify-vegetation -o dataset/vegetazione

:: edifici (Fase 10): le sagome di OpenStreetMap sull'area del terreno
costruisci-edifici                             :: chiede terreno ed estratto OSM (lo scarica se manca), fa tutto
geoworld build-buildings --osm dati/osm/nord-ovest-latest.osm.pbf --terrain dataset/terreno -o dataset/edifici
geoworld verify-buildings -o dataset/edifici

:: le stelle vere (Fase 12): il catalogo di Yale, dalla rete, una volta sola
geoworld build-stars -o dataset/stars.gst          :: in Unreal: geo.Sky.Catalog <il file>

geoworld test                                      :: 258 test, sorgente sintetico
```

Installazione, opzioni e conda a mano (se lo preferisci): `Pipeline/README.md`.
**Tutti i comandi della console di Unreal: `docs/comandi-unreal.md`** (in Unreal: `geo.Help`).
Da dove vengono i dati (DEM e ortofoto): `docs/dati.md`.
Quadro d'insieme delle sei fasi: `docs/programma.md`.
**Per riprendere il lavoro: `docs/consegna.md`.**
**Per studiare il progetto (e Unreal) da zero: `docs/manuale/00-indice.md`.**

## Verifica in Unreal

Vedi `docs/fase1-verifica.md`, `docs/fase2-verifica.md`, `docs/fase3-verifica.md`,
`docs/fase4-verifica.md`, `docs/fase5-verifica.md`, `docs/fase6-verifica.md`,
`docs/fase8-verifica.md` e `docs/fase9-verifica.md`.

Scorciatoie: `geo.Terrain.Demo <quote>` per il terreno,
`geo.Imagery.Demo <quote> <ortofoto>` per il terreno vestito,
`geo.Water.Demo <quote> <ortofoto> <acqua>` per l'acqua,
`geo.Vegetation.Demo <quote> <ortofoto> <vegetazione>` per gli alberi,
`geo.Buildings.Demo <quote> <ortofoto> <edifici>` per gli edifici,
`geo.Sky.Demo` per un giorno intero di corsa (`geo.Sky.Time 18:30` per un'ora precisa).
