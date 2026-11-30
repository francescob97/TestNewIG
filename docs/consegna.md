# GeoWorld — documento di consegna

Tutto quello che serve per riprendere il lavoro da solo.
Ultimo aggiornamento: 2026-11-28. Branch: `claude/charming-goodall-xd2r3g`.

---

## 1. Dove siamo

| Fase | Contenuto | Stato |
|---|---|---|
| 1 | Geodesia, georeferenziazione, origin rebasing | codice completo, **issue #1 aperta** |
| 2 | Pipeline dati offline (Python + GDAL) | completa, gira su dati veri |
| 3 | Loader asincrono, cache LRU, lettura dataset | **codice completo, mai compilato in UE** |
| 4 | Quadtree, selezione LOD, culling | **codice completo, mai compilato in UE** |
| 5 | Mesh, gonne, terreno a schermo | **codice completo, mai compilato in UE** |
| 6 | Ortofoto drappeggiate | **codice completo, mai compilato in UE** |
| 7 | **Entità, primo pezzo: la memoria condivisa**. Lo strato puro (`GeoEntities/Public/Entities`): lo stato canonico (ECEF, quaternione dal corpo FRD, velocità angolari nel corpo), le tre trappole in un file (NED/NEU, angoli CIGI locali e DIS in ECEF, Z del corpo giù e dell'attore su), l'estrapolazione dei nove algoritmi di DIS in una funzione (negli assi del corpo con il teorema del trasporto), il rientro morbido con `3u²−2u³`, l'ora di DIS e l'orologio della simulazione, il registro (chiave sorgente + numero, disordine, riavvii, silenzi, geoide), la tabella dei modelli (tipo DIS o `cigi N` → forme di scatole o asset, ripiego dichiarato); la memoria condivisa `GeoWorldEntities` (fotografia di 64 + 128·N byte, seqlock) e il generatore finto `geoworld demo-entities` (due aerei in virata coordinata, un elicottero, quattro auto al suolo sopra Torino; `--crowd N`); il modulo Unreal `GeoEntities`: il thread che legge, la coda MPSC, `UGeoEntitySubsystem` (attori solo per le più vicine, terreno disegnato sotto le auto, nomi sul Canvas, camera che segue), `geo.Entities.*`, riga "Entita'" nelle stampe | **da compilare e provare** (nessun materiale nuovo) — `docs/fase7-design.md` (sezione 13), `docs/fase7-verifica.md`, `docs/manuale/20-entita.md`. Poi CIGI, DIS, HLA |
| 7 | **Modelli dai file, primo pezzo (M1)**. Lo strato puro (`GeoEntities/Public/Models`): OpenFlight 15.x/16.x (record, palette, gerarchia, DOF con i limiti, switch, LOD, sequenze, istanze, riferimenti esterni, mesh, punti luce e codici IR tenuti da parte), OBJ con MTL, immagini SGI, la ricerca delle texture nominate con i percorsi di un'altra macchina, il rig (assi, mano, unità, UV in un punto solo; parti solo per DOF, switch, LOD); le regole `file` della tabella con `scale`, `yaw`, `offset`, `up`, `forward`; `geomodel_info`. In Unreal: la cartella dei modelli (anche fuori dal progetto), la lettura su un thread di lavoro, mesh/texture/materiali condivisi (`M_GeoEntity`, `Masked`, `Translucent`), un attore con le parti, LOD dalla camera, `geo.Entities.ModelFolder`, `ModelInfo`, `ReloadModels`, `Dof`, `Switch`. FBX e IVE: il messaggio dice come convertirli | **da compilare e provare**, anche con i `.flt` veri del database (i test usano file scritti dalla specifica); rilanciare `geo.Imagery.CreateMaterial` — `docs/modelli-design.md` (sezione 12), `docs/modelli-verifica.md`, `docs/manuale/21-modelli.md`. Poi M2 glTF e conversione, M3 articolazioni, M4 termica, M5 collisioni, M6 danno, M7 luci |
| 7 | **Modelli, secondo pezzo (M2): glTF, animazioni, conversione**. Lo strato puro: un lettore JSON nostro (`Models/Json.h`), glTF 2.0 (`Models/GltfReader.h`: `.gltf` con `.bin` o `data:`, `.glb`, accessor anche quantizzati e sparse, strisce e ventagli, materiali PBR e modi dell'alfa, texture dentro il file, scheletri nella posa di riposo, `KHR_lights_punctual` come punti luce, `KHR_texture_transform`), le pose e le curve (gradino, lineare con slerp, cubica di Hermite), le parti animate nel rig (`Prima · Posa · Dopo`), `anim` nella tabella. In Unreal: texture incorporate, `Metallic`/`Roughness`/`AlphaCutoff`/`IgnoreAlpha` nei tre `M_GeoEntity*`, le animazioni per entità a ogni frame, `geo.Entities.Animation`. Pipeline: `geoworld convert-models` (osgconv → `.flt`, FBX2glTF o Blender → `.glb`, come make, texture mancanti dette). Un `.glb` fatto davvero con Blender nei test | **da compilare e provare**; rilanciare `geo.Imagery.CreateMaterial` (parametri nuovi); provare il carro di Blender (`TestData/blender_tank.glb` con `anim 0`) e i glTF di prova del Khronos — `docs/modelli-design.md` (sezione 13), `docs/modelli-verifica.md` (sezione 10), `docs/manuale/21-modelli.md` |
| 7 | **Modelli, terzo pezzo (M3): le articolazioni**. Lo strato puro: `Models/Articulation.h` (convenzioni di DIS, posa → DOF di OpenFlight in un punto solo, moto attorno a un perno, curve a gradino/lineari/morbide, fotogrammi delle sequenze, catenaria), `Models/ModelDescriptor.h` (il descrittore `<modello>.geoworld.json`: articolazioni DIS per classe o tipo completo, CIGI, nomi; regole rotore/ruota/sterzo; curve; sequenze; stazioni; cavi; quello automatico dai nomi), `Models/RigDrive.h` (le cause sommate per parte, i limiti dei DOF, le velocità integrate, i punti che seguono le parti); il rig tiene i nodi che il descrittore nomina; il registro porta articolazioni, carichi, aspetto, aggancio. In Unreal: la guida delle parti a ogni frame, i cavi (cilindri del motore), i carichi sulle stazioni (il modello dalla tabella), `geo.Entities.Articulate`, `geo.Entities.Curve`, `geo.Entities.Store`, il descrittore in `geo.Entities.Dof` e `ModelInfo`; `geomodel_info` stampa il descrittore e i contenitori delle parti nella radice. Un descrittore d'esempio per il carro di Blender, provato nei test | **da compilare e provare**: il carro di Blender senza `anim` con `dis:4107 90`, `dis:4429 10`, `geo.Entities.Curve ... rinculo`, `geo.Entities.Store ... 1 2.9.105.1.1` — `docs/modelli-design.md` (sezione 14), `docs/modelli-verifica.md` (sezione 11), `docs/manuale/21-modelli.md` (21.13). |
| 7 | **Modelli, quarto pezzo (M4): la termica**. Lo strato puro `Models/Thermal.h`: zone a nodi concentrati (capacità, area, emissività, assorbimento, potenza, termostato `max_c`, temperatura fissa `fixed_c`, parte nell'acqua), il sole (Kasten-Young, Meinel, nuvole), il cielo (Swinbank), il suolo, la convezione (McAdams, poi v^0,8), la temperatura di recupero, Eulero implicito con T⁴ linearizzato (passo infinito = stazionario), le zone di serie per dominio scalate con la grandezza, la sezione `thermal` del descrittore, la zona di ogni parte, i falsi colori. La libreria tiene le parti delle zone. In Unreal: la termica di tutte le entità del registro un passo al secondo, con il meteo (aria alla quota, vento, nuvole, pioggia) e il cielo (sole); i falsi colori (`M_GeoEntity` con la luce propria), `geo.Entities.Thermal`, `ThermalView`, `ThermalSpeed`, `Engine`; `GetEntityThermal` per i sensori; `geomodel_info` stampa le zone | **da compilare e provare**: `geo.Entities.Thermal <entità>`, il motore spento e riacceso con il tempo accelerato, la notte serena, `geo.Entities.ThermalView 1` — `docs/modelli-design.md` (sezione 15), `docs/modelli-verifica.md` (sezione 12), `docs/manuale/21-modelli.md` (21.14). |
| 7 | **Modelli, quinto pezzo (M5): collisioni e interrogazioni**. Lo strato puro: `Models/Collision.h` (scatole e capsule per parte, nel mondo con lo stato del rig; assi separatori, punti più vicini di segmenti, scatola-capsula a sezione aurea; segmento contro forma; griglia; forme da sole e dal descrittore `collision` con la massa; energia; eventi una volta), `Entities/TerrainQuery.h` (HAT, segmento contro il terreno a passi e bisezione, normale). La libreria fa le forme del modello. In Unreal: le forme di ogni entità a schermo a ogni frame, le collisioni fra entità e degli aerei e munizioni con il terreno, gli eventi (registro, `OnEntityCollision`), `HeightOfTerrain`, `HeightAboveTerrain`, `TraceSegment`; `geo.Entities.Collisions`, `Shapes`, `HOT`, `HAT`, `LOS` | **da compilare e provare**: `geo.Entities.Shapes 1`, `geo.Entities.LOS camera <entità>` con una collina in mezzo, `geo.Entities.HOT` contro il riquadro — `docs/modelli-design.md` (sezione 16), `docs/modelli-verifica.md` (sezione 13), `docs/manuale/21-modelli.md` (21.15). |
| 7 | **Modelli, sesto pezzo (M6): il danno**. Lo strato puro: `Models/Damage.h` (lo switch del danno con una maschera per livello, la robustezza, le parti da staccare, i punti del fumo e del fuoco, i minuti dell'incendio, di serie o dal descrittore `damage`; la salute per parte, il livello, gli urti, il peggiore fra protocollo e noi), `Models/Effects.h` (sbuffi: ritmo, vita, salita, vento, grandezza, opacità; detriti: gravità, rimbalzi, attrito, rotazione), il fuoco nella termica. In Unreal: il danno di ogni entità dagli urti e dai comandi; lo switch, l'annerito (copie dei materiali per entità), fumo e fuoco (sfere con `M_GeoEffect`, nuovo nella fabbrica), le parti che volano via e rimbalzano, il motore spento e le articolazioni bloccate; `geo.Entities.Damage` | **da compilare e provare**; rilanciare `geo.Imagery.CreateMaterial` (`M_GeoEffect`); il carro di Blender `geo.Entities.Damage AUTO-1 3` — `docs/modelli-design.md` (sezione 17), `docs/modelli-verifica.md` (sezione 14), `docs/manuale/21-modelli.md` (21.16). |
| 7 | **Modelli, settimo pezzo (M7): luci, visibilità, assetto, effetti del moto**. Lo strato puro `Models/Visibility.h` (le luci di serie di aerei, veicoli e navi, i punti luce del modello, la sezione `lights`, i lampeggi, le luci di notte quando il protocollo tace; i pixel; il piano per quattro punti; le scie) e gli sbuffi del moto in `Effects.h`. In Unreal: un puntino per luce con la dimensione minima di 2,5 pixel, al più dodici fari di Unreal vicini di notte, il puntino da lontano sotto i 3 pixel, l'assetto sul terreno e sulle onde in `ComputeTransform`, scarico, polvere, scie; `geo.Entities.Lights`, `Attitude`, `MotionEffects` | **da compilare e provare**: di notte con `geoworld demo-entities`, un'auto in costa, una nave col vento forte — `docs/modelli-design.md` (sezione 18), `docs/modelli-verifica.md` (sezione 15), `docs/manuale/21-modelli.md` (21.17). I modelli sono finiti: poi CIGI, DIS, HLA |
| 7 | **CIGI 3.3: GeoWorld come generatore di immagini**. Lo strato puro: `Cigi/CigiPackets.h` (sedici pacchetti dell'host e sei dell'IG, l'ordine dei byte dal numero magico, i pacchetti sconosciuti saltati) e `Cigi/CigiTranslator.h` (la memoria di quello che l'host ha detto, il battito al registro, le rate e l'estrapolazione per differenze con l'arresto di chi tace, madri e figlie, standby; le parti con la z girata e le rate integrate; i componenti; il riassunto di cielo, atmosfera e strati del meteo; le viste; le domande una volta e periodiche; le risposte HAT/HOT, linee di vista e segmenti con un mondo di quattro funzioni). In Unreal: `FGeoCigiSource` (socket UDP e thread), `UGeoCigiSubsystem` (cielo, meteo con la foschia e la nebbia al suolo nuove, la camera attaccata dal subsystem delle entita' nello stesso frame, Start of Frame e risposte nell'ordine dei byte dell'host); `geo.Cigi.Listen`, `Stop`, `Status`, `Views`, `Camera`, `HideEntity`, `Environment`, `LocalTime`; le impostazioni CIGI. Python: `geoworld demo-cigi` | **da compilare e provare** con `geoworld demo-cigi` (firewall: rete privata), poi con un host vero — `docs/cigi-design.md`, `docs/cigi-verifica.md`, `docs/manuale/22-cigi.md`. |
| 7 | **DIS: GeoWorld in una rete DIS**. Lo strato puro: `Entities/Bytes.h` (comune con CIGI), `Dis/DisPdu.h` (Entity State, Entity State Update, Fire, Detonation, i parametri variabili, il timestamp, i testi), `Dis/DisTranslator.h` (la chiave a 48 bit, gli angoli rispetto a ECEF, le parti in radianti con la z girata, i carichi, l'accelerazione dei B riportata nel mondo, l'aspetto per dominio, un orologio per simulatore, il battito e i 12 s, l'esercitazione, le nostre entita', gli eventi), `Dis/DisPublisher.h` (la velocita' della camera, le soglie di 1 m e 3 gradi, il battito), `OrientationFromActorAxes`. In Unreal: `FGeoDisSource` (broadcast e multicast), `UGeoDisSubsystem` (`OnFire`, `OnDetonation`, i segni, la camera pubblicata); `geo.Dis.Listen`, `Stop`, `Status`, `Events`, `Publish`, `Timestamps`, `Clamp`; le impostazioni DIS. Python: `geoworld demo-dis`; le PDU di prova di open-dis | **da compilare e provare** con `geoworld demo-dis --to 127.0.0.1`, poi con una rete vera — `docs/dis-design.md`, `docs/dis-verifica.md`, `docs/manuale/23-dis.md`. |
| 7 | **HLA (RPR-FOM 2.0), modulo opzionale `GeoHla`**. Lo strato puro: `Hla/HlaEncoding.h` (la codifica di IEEE 1516.2 con gli allineamenti, le stringhe Unicode), `Hla/RprFom.h` (Spatial con le sue cinque forme, EntityType, Marking, DamageState, i booleani, ArticulatedParametersArray, il traduttore degli attributi a pezzi per oggetto, le interazioni WeaponFire e MunitionDetonation per nome d'oggetto, i 30 s di un federato caduto, la codifica per pubblicare); `Dis::FPublisher::Decide`. Unreal: `GeoHla.Build.cs` (l'RTI da `GEOWORLD_HLA_RTI`/`GEOWORLD_HLA_LIBS`, se no `WITH_GEOWORLD_HLA=0`), il federato evocato (`GeoHlaFederate.cpp`, solo con l'RTI), `UGeoHlaSubsystem` (eventi, camera pubblicata), `geo.Hla.Join`, `Leave`, `Status`, `Publish`; le impostazioni HLA | **da compilare** (senza RTI: deve solo compilare e dire che manca); con un RTI e l'RPR-FOM 2.0: **mai compilato ne' provato** — `docs/hla-design.md`, `docs/hla-verifica.md`, `docs/manuale/24-hla.md`. In alternativa un gateway DIS-HLA. |
| 7 | **Viste multiple (più camere)**. Lo strato puro: `Views/ViewChannels.h` (il frustum con i quattro angoli, la proiezione fuori asse di Unreal con la Z invertita e il piano lontano all'infinito, i canali affiancati, lo specchietto, gli assi girati come `FRotator`, la vista di un canale per la selezione) e `Quadtree::SelectTilesMulti` (una tile scartata solo se nessuna vista la vede, il dettaglio della più esigente; `SelectTiles` è il caso di una vista). Unreal: `UGeoViewsSubsystem` (una SceneCapture con la matrice nostra per vista, texture lineare, finestre di Slate con lo specchio, i modi occhio/mondo/punto fisso, l'esposizione comune, `GetViewTexture` per i widget), `UGeoQuadtreeSubsystem::SetExtraViewsProvider`, `UGeoEntitySubsystem::GetEntityViewPose`, le viste di CIGI in finestre (`geo.Cigi.ViewWindows`, impostazione *Cigi View Windows*); `geo.Views.List`, `Add`, `OffAxis`, `Channels`, `Mirror`, `Window`, `Pose`, `Eye`, `Remove`, `Lod`, `Exposure` | **da compilare e provare** (`geo.Views.Channels 3 180 40 960 540`: i bordi devono combaciare anche girando in fretta) — `docs/viste-design.md`, `docs/viste-verifica.md`, `docs/manuale/25-viste.md`. |
| — | **Il database in due bat, e i materiali per i sensori**. Pipeline: `geoworld database <profilo>` (`dbbuild.py`: i profili esempio/torino/regioni/italia o un riquadro, il piano con le stime e lo spazio su disco, le fasi `scarica` e `costruisci`, i file di OpenStreetMap e del mare riscaricati solo se cambiati sul server (ETag/Last-Modified ricordati in `<file>.info.json`), l'impronta degli ingressi di ogni strato e la ricostruzione a cascata, `database.json`, `LEGGIMI.txt`, `ATTRIBUZIONI.txt`, `stato.json`, `log.txt`); `build --bbox` per il terreno; `build-materials`, `verify-materials`, `inspect-materials` (`matclasses.py`, `matformat.py`, `matbuild.py`: 21 materiali con le proprieta' per infrarosso, vicino infrarosso e radar, ricavati da WorldCover, terreno, acqua, strade, edifici; tile `.gmt` in una piramide bucata); `scarica-database.bat`, `costruisci-database.bat`. C++: `MaterialClasses.h`, `MaterialTileFormat.h` (con `FMaterialPyramid`). Unreal: `UGeoDatabaseSubsystem`, `geo.Database.Open`, `geo.Database.Info`, l'impostazione Database On Start | **da provare**: `scarica-database.bat` e `costruisci-database.bat` con `esempio`, poi `geo.Database.Open`; i materiali non li usa ancora nessuno in Unreal (i sensori sono il passo dopo) — `docs/database-design.md`, `docs/database-verifica.md`, `docs/manuale/26-database.md`. Poi i sensori, e le istanze sincronizzate |
| — | **Tre macchine** (scarica online, costruisce offline, Unreal). Pipeline: `geoworld trasferisci` e `geoworld pacchetto-unreal` (`portable.py`: la copia incrementale nelle due direzioni che non cancella niente e non sovrascrive un file piu' nuovo, lo specchio per l'ambiente Python, lo spazio controllato prima, il messaggio per FAT32; il kit con `micromamba env export --explicit` e i pacchetti della cache; il pacchetto Unreal con i Binaries, `Database\<profilo>` senza intermedi e `DatabaseOnStart` scritto nel `DefaultGame.ini` della copia); `trasferisci.bat`, `pacchetto-unreal.bat`; `geoworld.bat` guarda l'ambiente prima di micromamba, lo rifa' dal kit senza rete (`geoworld ambiente offline`, e da solo quando serve); l'impronta dei file scaricati senza la data (dimensione e versione del server: la copia non fa ricostruire), con la migrazione degli `stato.json` di prima (`fingerprintVersion` 2: le impronte vecchie riconosciute e riscritte, niente da rifare); la fase `costruisci` non chiede niente alla rete, neanche per il piano. C++: `UGeoDatabaseSubsystem::ResolveFolder` (i percorsi relativi dalla cartella del progetto). Test: `test_portable.py` (42), `test_batch_files.py` (5), `test_database.py` (+1) | **da provare**: su A `trasferisci.bat` sulla chiavetta, su B (scollegata) dalla chiavetta al disco, `geoworld.bat` senza scaricare niente, `costruisci-database.bat esempio`, `pacchetto-unreal.bat esempio` e Play sulla terza; la riserva `geoworld ambiente offline` — `docs/tre-macchine.md` |
| — | **In volo, e la macchina potente**. Unreal: le celle di edifici, alberi e lampioni scelte in ORIZZONTALE (la quota decide solo la banda; sopra un tetto niente), il cerchio che si allunga verso dove si va e le celle davanti prima (`Mesh/GroundCells.h`: `FCameraMotion`, `FViewer`, `FLookAhead`, `CellsAround`, `BandForCell`, `SortJobs`); i lavori lanciati a ogni frame appena un worker si libera (meta' dei core, 4..12), prima i buchi, poi il dettaglio, poi il terreno affinato; le consegne a tempo (~3 ms per frame); il componente degli edifici riusato; raggi di default 8 km (edifici, fino a 12 km di quota) e 3 km (alberi); `geo.Buildings.Stats` e `geo.Vegetation.Stats` con velocita' e coda. Pipeline: `build-buildings --jobs` (i blocchi in piu' processi), passato dal database. Test: `geovegetation_tests` (sezione 7), `test_buildings.ParallelBlocks`, `test_database` (+1) | **da compilare e provare in volo**: `geo.Buildings.Stats` mentre si vola veloci (la coda deve svuotarsi), e gli edifici a 3-5 km di quota; sulla macchina potente `costruisci-database.bat italia --parallel 5` — `docs/manuale/17-edifici.md` (17.7), `docs/tre-macchine.md` |
| 8 | **Strade, ferrovie, piste** da OpenStreetMap: dipinte sul terreno, **3D da vicino** | dipinte provate dall'utente (si vedono); strade 3D provate ("manca la tridimensionalita'"), **rifatte: carreggiata in piano, scarpate, marciapiedi, guardrail, ponti con parapetti e pile — da compilare e provare** — `docs/fase8-design.md`, `docs/fase8-verifica.md`, `docs/strade-3d.md` |
| dopo | **Flash quando la geometria si affina**: le figlie sostituivano il padre in un frame | **geomorphing e dissolvenza, da compilare e provare** — `docs/strade-3d.md`, sezione 2 |
| dopo | **Flash del rebase**: l'origine del mondo stava alla quota della camera, e a ogni rebase cielo e nebbia saltavano | **corretto, da riprovare** — `docs/strade-3d.md`, sezione 2 |
| 9 | **Acqua**: mare (anche **aperto**, con tile virtuali dove il terreno non c'è), laghi, fiumi scavati nel terreno, Single Layer Water, onde di Gerstner dal vento; **stampe della posizione** a destra (lat, lon, quota, s.l.m., dal suolo, rotta, vento) | provata due volte: il fiume era una fossa "a vertici alti e bassi"; **corretto** (quote finte fuori dal DEM, profili cuciti, sponda a V, acqua stretta appoggiata); la seconda prova girava su un dataset d'acqua vecchio, ora segnalato in rosso; **da riprovare con l'acqua rifatta** — `docs/fase9-design.md` (sezione 12), `docs/fase9-verifica.md` (sezione 0), `docs/manuale/13-acqua.md` |
| — | **Vento**: simulazione in ogni punto e a ogni quota (strato limite e rugosità, rotazione, venti in quota, rilievi con ridosso e vento verticale, raffiche coerenti trasportate, variabilità); onde dal vento sul mare, stampe, frecce di debug, `GetWindNorthEastUp` per i Blueprint | **da provare** — `docs/vento-design.md`, `docs/vento-verifica.md`, `docs/manuale/14-vento.md` |
| — | **Fulmini e tuono**: nei nuclei dei temporali (Poisson diradato), nube-suolo e nella nube, colpi di ritorno che fanno sfarfallare il lampo, canale frattale con i rami, luce sul paesaggio, tuono sintetizzato (ritardo di 3 s per km, rombo, acuti che spariscono con la distanza) su un thread di lavoro; `geo.Weather.Storm`, `geo.Weather.Strike`, evento Blueprint `OnLightningStrike` | **da compilare e provare** (serve `geo.Imagery.CreateMaterial` per `M_GeoLightning`) — `docs/meteo-design.md` (2.8, 2.9, 3.7), `docs/meteo-verifica.md` (sezione 6) |
| — | **Pioggia, neve, grandine**: rovesci che viaggiano con il vento in quota, tipo dalla quota (zero termico, quota neve, neve mista), grandine nei nuclei; particelle attorno alla camera (una mesh aperta dal materiale), suolo bagnato e innevato in `M_GeoTerrain` e `M_GeoRoad`, visibilità con la nebbia; stampe, overlay, `GetPrecipitationAt` per i Blueprint | **da compilare e provare** (serve `geo.Imagery.CreateMaterial`) — `docs/meteo-design.md`, `docs/meteo-verifica.md`, `docs/manuale/15-meteo.md` |
| — | **Nuvole**: cumuli di bel tempo (copertura misurata sullo shader, base piatta, cima a cupola, bordi sfrangiati) e nubi di pioggia dalla stessa mappa dei rovesci (torri sui temporali, cielo coperto sui fronti), con la VolumetricCloud di Unreal; mappa meteo su un thread di lavoro, spostata dal vento; shader HLSL e C++ insieme, provato dai test; fulmini che partono dalla base e accendono la nuvola; `geo.Weather.Clouds`, `geo.Weather.CloudDensity` | **da compilare e provare** (serve `geo.Imagery.CreateMaterial` per `M_GeoClouds`) — `docs/meteo-design.md` (2.10, 3.8), `docs/meteo-verifica.md` (sezione 7) |
| — | **Ghiaccio e grandine sul terreno**: il ghiaccio segue lo zero termico (bagnato che gela, gelicidio con la pioggia imposta, disgelo), velo lucidissimo nel materiale; la grandine si posa in strisce sotto i nuclei su una griglia al suolo di 120 km (thread di lavoro, texture aggiornata sul posto) e fonde con il caldo, a chicchi da vicino; il nodo "Meteo sul suolo" ora è HLSL e C++ insieme, provato dai test; `geo.Weather.Ice`, `geo.Weather.HailGround`, `GroundIce`/`GroundHail` per i Blueprint | **da compilare e provare** (serve `geo.Imagery.CreateMaterial`) — `docs/meteo-design.md` (2.6, 2.11, 3.3), `docs/meteo-verifica.md` (sezione 8) |
| 11 | **Vegetazione, le piante**: la copertura del suolo di ESA WorldCover (10 m, letta dalla rete a pezzi solo per l'area del terreno: `geoworld build-vegetation`), tile `.gvg`; alberi su una griglia geografica fissa (sempre gli stessi, nessuna cucitura), latifoglie, conifere, pini domestici e arbusti dalla quota e dalla latitudine, limite del bosco e pendenza; una **libreria di modelli** in Project Settings (di default otto modelli **Nanite** cotti nell'editor da `geo.Vegetation.CreateModels`, o modelli propri adattati dai bounds; senza, forme fatte da codice a due LOD); celle di ~600 m attorno alla camera con tre bande (tutti, la meta', un quarto) e isteresi, HISM con i dati per istanza, sul terreno DISEGNATO (rifatte quando si affina); `M_GeoVegetation` con vento (MPC `VegetationWind`) e neve; `geo.Vegetation.*` | **da compilare e provare** (serve `geo.Imagery.CreateMaterial` per `M_GeoVegetation`, poi `geo.Vegetation.CreateModels`) — `docs/vegetazione-design.md`, `docs/vegetazione-verifica.md`, `docs/manuale/16-vegetazione.md`. Gli animali: dopo |
| 10 | **Edifici e monumenti**: le sagome di OpenStreetMap (`geoworld build-buildings`, o `costruisci-edifici.bat` che scarica anche l'estratto), tile `.gbd` al livello 15 con classe, altezze (dai tag o stimate), tetto, colori, id OSM e Wikidata; parti (`building:part`) disegnate al posto del contorno, che resta "solo contorno" per i monumenti; a runtime celle (= tile) entro 6 km con tre bande, una `FDynamicMesh3` per cella fatta sul worker (ear clipping con i cortili, muri dalla quota piu' bassa del terreno disegnato, tetti a falde su sagome semplici) in un `UDynamicMeshComponent`; `M_GeoBuilding` con finestre e marcapiani disegnati, neve e bagnato; **monumenti** da una libreria in Project Settings (id → static mesh, anche Nanite); `geo.Buildings.*` | **da compilare e provare** (serve `geo.Imagery.CreateMaterial` per `M_GeoBuilding`) — `docs/edifici-design.md`, `docs/edifici-verifica.md`, `docs/manuale/17-edifici.md` |
| 12 | **Il giorno e la notte** (primo pezzo dell'atmosfera): l'orologio (data, ora locale con l'ora legale, velocità), il sole e la luna calcolati per la camera (Meeus: sole ~0,01°, luna 120 termini con parallasse e fase; `Sky/Astronomy.h`), levate e tramonti; il sole del livello girato (la SkyAtmosphere fa il resto), la luna come seconda luce dell'atmosfera, l'esposizione −2 stop di notte (Post Process Volume), la nebbia scalata con la luce, stelle/Via Lattea/luna con le fasi su una sfera additiva (`M_GeoNightSky`), le finestre accese in `M_GeoBuilding`, la pioggia e i fulmini legati alla luce; `geo.Sky.*` | **da compilare e provare** (serve `geo.Imagery.CreateMaterial`) — `docs/cielo-design.md`, `docs/cielo-verifica.md`, `docs/manuale/18-cielo.md`. Le stelle vere e i pianeti: riga sotto |
| 12 | **Le brezze** (secondo pezzo dell'atmosfera): i venti che fa il sole, sommati al campo del vento con il loro profilo e la corrente di ritorno in quota — brezza di mare e di terra (una mappa dell'acqua di 96 km attorno alla camera, sfumata), anabatica e catabatica sui pendii (con l'esposizione al sole), di valle e di monte; uno stato termico che insegue il sole con il suo ritardo (l'orologio del cielo), spento da nuvole, pioggia e vento forte; onde, stampe e frecce le vedono; `geo.Weather.Breezes`, `geo.Weather.BreezeStrength` (`Weather/Breeze.h`) | **da compilare e provare** — `docs/vento-design.md` (2.6), `docs/vento-verifica.md` (5b), `docs/manuale/14-vento.md` (14.6) |
| 12 | **I lampioni** (terzo pezzo dell'atmosfera): ricostruiti dalle strade del dataset vettoriale — il tag `lit` di OSM (nel byte riservato del record: le tile vecchie funzionano) o la classe e la rete di strade di casa attorno, lampione per lampione; linee ricucite, passo fisso, lati per larghezza, mai su un'altra carreggiata (anche agli angoli); fotocellule per circuito (15–60 lux, isteresi la mattina, prima con le nuvole), riduzione del flusso di notte, sodio o LED per comune. In Unreal: celle del livello 14, punti luce aperti verso la camera fino a 8 km (`M_GeoStreetLight`), pali con il vetro acceso fino a 700 m (`M_GeoStreetLamp`), 48 spot sui lampioni accesi piu' vicini; `geo.Lights.*` (`Roads/StreetLights.h`) | **da compilare e provare** (serve `geo.Imagery.CreateMaterial`; per il tag `lit` rifare il dataset delle strade) — `docs/lampioni-design.md`, `docs/lampioni-verifica.md`, `docs/manuale/19-lampioni.md` |
| 12 | **Le stelle vere e i pianeti** (quarto pezzo dell'atmosfera): le 9.110 stelle del catalogo di Yale (`geoworld build-stars`, dominio pubblico, scaricato dal CDS; file `.gst` di 109 KB), portate alla data dalla precessione (Meeus 21), in un componente di istanze a 150 km girato con il cielo (un cielo **specchiato**: dal destrorso al sinistrorso serve una riflessione, che un quaternione non fa); colore dal B-V, magnitudine limite dal crepuscolo e dalla luna, estinzione e scintillazione vicino all'orizzonte (`M_GeoStars`, `Sky/StarShader.inl`); le stelle finte si spengono. Mercurio, Venere, Marte, Giove, Saturno dagli elementi orbitali del JPL (Keplero, tempo della luce, magnitudini, anelli di Saturno). `geo.Sky.Catalog`, `geo.Sky.Planets`, `geo.Sky.StarBrightness`, `geo.Sky.LookAt`; riga "Pianeti" nelle stampe (`Sky/Stars.h`) | **da compilare e provare** (serve `geo.Imagery.CreateMaterial`; il catalogo con `geoworld build-stars`, mai scaricato da qui: il proxy blocca il CDS) — `docs/cielo-design.md` (5.6), `docs/cielo-verifica.md` (3b), `docs/manuale/18-cielo.md` (18.7) |
| — | Animali | da collocare: dopo, se servono ancora |
| dopo | **Residenza**: selezione indipendente dalla vista, precarico da posizione e velocità, mesh nascoste | **codice completo, mai compilato in UE** — `docs/residenza-design.md` |
| dopo | **Terza prova**: niente flash grigi (tile mostrate solo vestite), isteresi sul LOD, nuvole tolte con la maschera SCL | **codice completo, da riprovare** — `docs/prova-torino-3.md` |
| dopo | **Seconda prova**: soglia 8 px, mesh a passo 2, meno dettaglio fuori vista, wireframe spento: da 18 a 2,5 milioni di triangoli | **codice completo, da riprovare** — `docs/prova-torino-2.md` |
| dopo | **Prima prova su Torino**: materiale corretto, scene Sentinel, mipmap, mesh su thread, tutta Italia | **codice completo, da ricompilare e riprovare** — `docs/prova-torino.md` |

**Avvertenza sul C++:** nessuna riga di C++ di questo progetto e' mai stata
compilata con Unreal Engine. L'ambiente in cui e' stato scritto e' Linux senza
il motore. Quello che **e'** stato verificato:

* tutta la matematica pura, con test numerici eseguiti: **316 test C++** in
  totale (37 Fase 1 + 22 Fase 3 + 84 Fase 4 e residenza + 41 Fase 5 e
  geomorphing + 52 Fase 6 + 80 Fase 8), piu' 150 test Python;
* le convenzioni UE controllate staticamente (bilanciamento parentesi,
  posizione dei `.generated.h`, guardie `WITH_EDITOR`, macro di export);
* il formato dei file, letto dal codice C++ vero contro un dataset vero.

Al primo build su Windows aspettati errori di compilazione da sistemare. Quelli
gia' incontrati e corretti, per riconoscerli se tornano:

| Sintomo | Causa |
|---|---|
| `cannot open source file "Unreal/..."` | tre moduli avevano tutti una cartella `Public/Unreal`. Ora si chiamano `Georeference`, `Streaming`, `Lod`. Se compare su file nuovi: **rigenera i project file di Visual Studio** |
| errore su un parametro chiamato come un membro | Unreal tratta lo shadowing come ERRORE. Convenzione: prefisso `In` (`bInEnabled`). Lo intercetta `Tools/CheckShadowedParameters.py` |
| In Play, a ogni rebase: due "[GeoLod] Teletrasporto riconosciuto" di fila, lag, terreno che lampeggia | la cache della camera (`PlayerCameraManager`) si aggiorna a fine frame: nel frame del rebase era nelle coordinate vecchie, e il LOD vedeva un salto di 10 km andata e ritorno. **Corretto** in `UGeoreferenceSubsystem::CameraManagerLocation`; il messaggio ora dice di quanto e' il salto e se e' subito dopo un rebase. Anche un frame lento in volo veloce non conta piu' come teletrasporto |
| `C4458: declaration of 'X' hides class member` su una variabile locale | come sopra, ma per una variabile dentro una funzione membro, spesso perche' il MEMBRO e' arrivato dopo (successo con `Ground` in `UGeoWeatherSubsystem`). Ora `CheckShadowedParameters.py` guarda anche le variabili nei `.cpp` e le classi annidate; per lo strato puro i test standalone compilano con `-Werror=shadow` |
| errori di `std::max`, `std::numeric_limits` | include della standard library che gcc tira dentro da solo e MSVC no |
| `geo.Terrain.Demo` (o un altro `Open`/`Demo`) non apre un dataset il cui percorso ha degli spazi | la console di Unreal divide gli argomenti a ogni spazio, anche fra virgolette. **Corretto**: i comandi che aprono un dataset rimettono insieme i percorsi fra virgolette (`GeoCore/Public/GeoConsoleArgs.h`). Scrivi il percorso fra virgolette: `geo.Terrain.Demo "C:\Unreal Projects\...\dted"` |
| `ModuleNotFoundError: No module named 'PIL'` lanciando un comando Python | manca Pillow, che serve solo alle ortofoto. Con `geoworld` non succede (c'e' in `environment.yml`); con un ambiente conda fatto a mano: `conda install -c conda-forge pillow` |
| `C2084: function 'X' already has a body` su una funzione in un namespace anonimo | **build unity**: Unreal incolla piu' .cpp dello stesso modulo in una sola unita' di traduzione, e due namespace anonimi diventano lo stesso namespace. Non rinominare: metti la funzione in un header condiviso. Lo intercetta `Tools/CheckUnityCollisions.py` |
| `C2039: 'X' is not a member of Y` su una classe nostra | nome di metodo sbagliato. Lo intercetta `Tools/CheckOwnApiCalls.py`, che suggerisce anche il nome giusto |
| `C2106: '=': left operand must be l-value`, `C2105: '++' needs l-value` su una riga che sembra giusta | un nome che in Unreal e' una **macro**: `size_t PI = 0` diventa `size_t (3.14f) = 0` (successo in `GltfReader.h`). Anche `DELTA`, `SMALL_NUMBER`, `check`, `TEXT`, e da `windows.h` `near`, `far`, `small`, `IN`, `OUT`... Lo intercetta `Tools/CheckEngineMacroNames.py` (regola 8 di `CheckSourceDiscipline.sh`) |
| `C4459: declaration of 'X' hides global declaration` | **build unity**: un nome di file (namespace anonimo) di un altro `.cpp` dello stesso blocco diventa globale, e un parametro con lo stesso nome lo nasconde (successo con `MinSpeedMs` di `GeoFlyPawn.cpp`). Rinomina il parametro. Lo intercetta `Tools/CheckUnityCollisions.py` |
| `C2653: 'X': is not a class or namespace name` in un file che nessuno ha toccato | **build unity**: il file usava un namespace (o un tipo) senza includerne l'header, e compilava solo perche' un altro `.cpp` dello stesso blocco lo includeva prima; un file nuovo nel modulo ha cambiato i blocchi (successo con `SharedMemory::Name`). Includi l'header nel file che lo usa. Lo intercetta `Tools/CheckUnityCollisions.py` |
| `missing type specifier` su una riga `static FAutoConsoleCommand...` | il tipo non esiste. **`FAutoConsoleCommandWithArgs` NON esiste**: i validi sono `FAutoConsoleCommand` (che accetta anche un delegato con argomenti), `...WithWorld`, `...WithWorldAndArgs`, `...WithOutputDevice`, `...WithArgsAndOutputDevice`, `...WithWorldArgsAndOutputDevice`. Lo intercetta la regola 5 di `CheckSourceDiscipline.sh` |
| `unresolved external symbol` su una funzione dello strato puro | in Unreal ogni modulo e' una DLL: un simbolo definito in un `.cpp` non e' visibile fuori se non esportato. **Lo strato puro e' header-only**, appunto per non doverlo esportare. Lo intercetta `Tools/CheckModuleExports.py` |
| `C2664: ... cannot convert argument 1 from 'const wchar_t *' to '...TCheckedFormatStringPrivate...'` su un `FString::Printf` | da UE 5.5 il formato di `Printf` si controlla in compilazione e deve essere un letterale `TEXT("...")`: niente `bCond ? TEXT("a") : TEXT("b")` come formato. Successo con `M_GeoRoad`. Lo intercetta la regola 6 di `CheckSourceDiscipline.sh` |
| `LNK2005: ... already defined` su una funzione dello strato puro | funzione DEFINITA in un header senza `inline`: ogni `.cpp` che lo include ne fa una copia. Mai successo, ma `Detail::PriorityFromError` era cosi' fino alla residenza. Lo intercetta la regola 3 di `Tools/CheckModuleExports.py` |
| `C4456: declaration of 'X' hides previous local declaration` dentro una lambda | una variabile della lambda con lo stesso nome di una della funzione che la contiene (anche se la lambda non la cattura). Mai arrivato su Windows: trovato rileggendo le strade 3D della Fase 9 (`Heights` era sia il subsystem delle quote sia le quote scavate). **Nessuno script lo intercetta ancora**: rileggere i nomi nelle lambda dei lavori |
| Un fiume in una fossa di centinaia di metri, "a vertici alti e bassi" | non un errore di compilazione: la pipeline dell'acqua leggeva come terreno i post che la pipeline del terreno riempie col livello del mare (fuori dal DEM, ai bordi). Corretto in `TerrainSampler.heights`. La lezione: un "non lo so" non deve mai diventare un numero. Lo intercetta `geowater_tests`, sezione 8, sul Po vero |
| Il fiume è ancora in una fossa dopo la correzione; riga rossa "Acqua VECCHIA" | Unreal apre un dataset d'acqua fatto con la pipeline di prima (non rifatto, o rifatto in un'altra cartella). Il motore ora confronta `rulesVersion` del manifest con `WaterRulesVersion` e lo dice; `verify-water` pure. `docs/fase9-verifica.md`, sezione 0.1 |

Dopo aver aggiunto file o cartelle: tasto destro sul `.uproject` ->
**Generate Visual Studio project files**. IntelliSense non li vede finche' non
lo fai, e segnala include inesistenti che il compilatore invece risolve.

---

## 2. Comandi, in ordine di utilita'

### Pipeline dati (Windows: `geoworld.bat`, niente da installare)

La prima volta `geoworld` scarica micromamba e prepara in `Pipeline\ambiente\`
un Python con GDAL e PROJ (~1 GB, 5-15 minuti); poi parte subito. Si puo'
anche fare doppio clic su `geoworld.bat`: prepara e lancia `check-env`.
In PowerShell si scrive `.\geoworld`.

```bat
cd Pipeline
geoworld check-env                              :: SEMPRE per primo
costruisci-dted                                 :: i tuoi .dt2 -> dataset, in un colpo (chiede la cartella)
geoworld fetch --area test -o dati/copernicus   :: DEM libero, 19 MB
geoworld build -i "dati/copernicus/*.tif" -o dataset/test
geoworld verify -o dataset/test
geoworld test                                        :: 258 test

:: Fase 8: strade su Torino (dettagli in docs/fase8-verifica.md)
geoworld fetch-osm --area torino -o dati/osm
geoworld build-roads -i dati/osm/nord-ovest-latest.osm.pbf -o dataset/strade_torino --bbox 7.55 45.00 7.80 45.15
geoworld verify-roads -o dataset/strade_torino

:: Fase 9: acqua (dettagli in docs/fase9-verifica.md)
geoworld fetch-water -o dati/acqua
geoworld build-water --osm dati/osm/nord-ovest-latest.osm.pbf --sea dati/acqua/water-polygons-split-4326.zip --terrain dataset/terreno -o dataset/acqua_torino --bbox 7.55 45.00 7.80 45.15
geoworld verify-water -o dataset/acqua_torino

:: Vegetazione (dettagli in docs/vegetazione-verifica.md): WorldCover dalla rete, sull'area del terreno
costruisci-vegetazione                          :: chiede il dataset del terreno, fa tutto (o a mano:)
geoworld build-vegetation --terrain dataset/terreno -o dataset/vegetazione
geoworld verify-vegetation -o dataset/vegetazione

:: Edifici (dettagli in docs/edifici-verifica.md): le sagome di OSM, sull'area del terreno
costruisci-edifici                              :: chiede terreno ed estratto OSM (lo scarica se manca), fa tutto (o a mano:)
geoworld build-buildings --osm dati/osm/nord-ovest-latest.osm.pbf --terrain dataset/terreno -o dataset/edifici
geoworld verify-buildings -o dataset/edifici

:: Stelle vere (dettagli in docs/cielo-verifica.md, 3b): il catalogo di Yale, una volta sola
geoworld build-stars -o dataset/stars.gst

:: Entita' finte in memoria condivisa (dettagli in docs/fase7-verifica.md): aerei, elicottero, auto sopra Torino
geoworld demo-entities                          :: Ctrl+C per fermare; --lat --lon altrove, --rate N, --crowd N
geoworld convert-models D:\db\Models             :: .ive -> .flt (osgconv), .fbx .blend .dae ... -> .glb (FBX2glTF, Blender)
```

`check-env` e' l'unico comando che sta fra te e un dataset sbagliato di 48
metri: dice se la griglia geoidica c'e' davvero e quale installazione di PROJ
sta vincendo.

### Test C++ senza Unreal

```bat
cmake -S Plugins/GeoWorld/Tools/StandaloneTests -B build
cmake --build build
build\Debug\geocore_tests.exe                       :: 51 test
build\Debug\geotiles_tests.exe dataset\test         :: 22 test
build\Debug\geoquadtree_tests.exe                   :: 86 test
build\Debug\geomesh_tests.exe                       :: 41 test
build\Debug\geoimagery_tests.exe                    :: 52 test
build\Debug\georoads_tests.exe                      :: 135 test (dalla radice del repository)
build\Debug\geowater_tests.exe Plugins\GeoWorld\Source\GeoTiles\TestData\water_fixture.gwa   :: 71 test (anche il Po vero e il mare aperto)
build\Debug\geoweather_tests.exe                    :: 109 test (il vento e le brezze, pioggia e neve, fulmini, nuvole, ghiaccio e grandine al suolo)
build\Debug\geovegetation_tests.exe Plugins\GeoWorld\Source\GeoTiles\TestData\vegetation_fixture.gvg   :: 34 test (la vegetazione)
build\Debug\geobuildings_tests.exe Plugins\GeoWorld\Source\GeoTiles\TestData\buildings_fixture.gbd    :: 26 test (gli edifici)
build\Debug\geosky_tests.exe                       :: 60 test (il cielo: sole, luna, ora legale, notte, stelle vere, pianeti)
build\Debug\geoentities_tests.exe Plugins\GeoWorld\Source\GeoTiles\TestData\entities_fixture.bin   :: 97 test (le entita': frame, estrapolazione, tempo, registro, modelli, memoria condivisa, la fixture di Python)
build\Debug\geomodels_tests.exe                     :: 48 test (i modelli: OpenFlight, OBJ, SGI, texture, il rig)
build\Debug\geogltf_tests.exe Plugins\GeoWorld\Source\GeoTiles\TestData\blender_tank.glb   :: 50 test (glTF, animazioni, un .glb di Blender)
build\Debug\geoarticulation_tests.exe Plugins\GeoWorld\Source\GeoTiles\TestData\blender_tank.glb Plugins\GeoWorld\Source\GeoTiles\TestData\blender_tank.geoworld.json   :: 48 test (le articolazioni)
build\Debug\geothermal_tests.exe                   :: 46 test (la termica)
build\Debug\geocollision_tests.exe                 :: 43 test (collisioni e interrogazioni)
build\Debug\geodamage_tests.exe                    :: 30 test (il danno e gli effetti)
build\Debug\geovisibility_tests.exe                :: 22 test (luci, visibilita', assetto, effetti del moto)
build\Debug\geomodel_info.exe D:\db\Models\x.flt D:\db\Models   :: cosa c'e' dentro un modello (.flt .obj .gltf .glb), senza Unreal
Plugins\GeoWorld\Tools\CheckSourceDiscipline.sh      :: serve bash (Git Bash)
```

`geotiles_tests` accetta come argomento la cartella di un dataset e ne verifica
indici, header e giunzioni leggendoli davvero.

### Console di Unreal

**L'elenco completo, con la spiegazione di ognuno: `docs/comandi-unreal.md`** (166 comandi,
generato dal codice). Dentro Unreal: `geo.Help` (i gruppi) e `geo.Help Weather`
(un gruppo). Qui sotto i piu' usati.

```
geo.Help [gruppo]              i comandi (tutti: docs/comandi-unreal.md)
geo.Diag                       diagnosi del jitter (vedi issue #1)
geo.Debug 1                    overlay
geo.SpawnMarkers               cubi di verifica sull'Italia
geo.Goto <lat> <lon> [quota]   teletrasporto su coordinate (quota ellissoidica)
geo.Goto <nome> [quota]        teletrasporto su un luogo noto (quota SUL SUOLO)
geo.Places                     elenco dei 28 luoghi noti
geo.Fly                        camera di volo nel Play, velocita' ~ quota
geo.Fly.Speed <x>              moltiplicatore della velocita' di volo
geo.ViewSpeed <1..8> [x]       velocita' della camera del viewport dell'editor

geo.Tiles.Demo <cartella>      fa tutto in un colpo: apri, vai, carica, mostra
geo.Tiles.Open <cartella>      apre un dataset
geo.Tiles.Info                 livelli, quote, indici in memoria
geo.Tiles.Stats                cache, hit rate, tempi di caricamento
geo.Tiles.LoadAround [liv] [r] carica un riquadro di tile attorno alla camera
geo.Tiles.Load <livello>       carica la tile sotto la camera
geo.Tiles.Debug <0|1>          overlay con le statistiche di streaming
geo.Tiles.Draw <0|1>           volumi delle tile disegnati nel mondo
geo.Tiles.Budget <MB>          budget della cache a caldo
geo.Tiles.Clear                svuota

geo.Lod.Demo <cartella>        apre, si posiziona e accende la selezione LOD
geo.Lod.Error <pixel>          soglia dell'errore su schermo (la manopola del LOD)
geo.Lod.Freeze <0|1>           congela la vista: mostra cosa il culling ha scartato
geo.Lod.Draw <0|1>             tassellatura scelta, un colore per livello
geo.Lod.Stats                  nodi visitati, scarti, tempo di selezione
geo.Lod.Margin <fattore>       allargamento del frustum (solo nel modo classico)

geo.Lod.ViewIndependent <0|1>  1 = tile tutto attorno, il frustum lo fa Unreal (default)
geo.Lod.Prefetch <0|1>         piano di residenza e precarico (default 1)
geo.Lod.Lookahead <s>          quanti secondi avanti prevedere (default 12)
geo.Lod.Safety <fattore>       anello di sicurezza in RAM (default 0.5; 0 = spento)
geo.Terrain.MeshBudget <N>     mesh tenute costruite, visibili + nascoste (default 2000)
geo.Terrain.Warmup <N>         mesh consegnate per frame dopo un salto (default 16; 0 = spento)
geo.Terrain.Shadows <0|1>      ombre del terreno (default 0: le foto le hanno gia', e costano)
geo.Terrain.Threads <N>        mesh in costruzione sui thread di lavoro (default 6)
geo.Terrain.MeshStep <1|2|4>   un post ogni N nella mesh (default 2)
geo.Lod.OutOfView <fattore>    meno dettaglio fuori vista (default 4; 1 = uguale ovunque)
geo.Quality <portatile|workstation>  tutte le manopole insieme

geo.Terrain.Demo <cartella>    apre un dataset e disegna il terreno vero
geo.Terrain.Enable <0|1>       costruzione della geometria
geo.Terrain.Wireframe <0|1>    reticolo dei triangoli
geo.Terrain.Skirt <0|1>        gonne ai bordi: spegnile per VEDERE le crepe
geo.Terrain.FlipWinding <0|1>  se il terreno e' invisibile dall'alto, e' questo
geo.Terrain.Budget <N>         tile costruite per frame (default 4)
geo.Terrain.Stats              tile in scena, triangoli, tempo di costruzione

geo.Imagery.Demo <q> <o>       terreno vestito con le ortofoto, in un colpo
geo.Imagery.Open <cartella>    apre un dataset di ortofoto
geo.Imagery.Enable <0|1>       drappeggio
geo.Imagery.Checker <0|1>      scacchiera: e' cosi' che si verificano le UV
geo.Imagery.Budget <N>         texture create per frame
geo.Imagery.Stats              statistiche del drappeggio
geo.Imagery.CreateMaterial     costruisce M_GeoTerrain, M_GeoRoad, M_GeoWater e MPC_GeoWater (solo editor) -- RIFALLO dopo ogni aggiornamento

geo.Roads.Demo <q> <o|-> <s>   terreno, ortofoto (o "-") e strade, in un colpo
geo.Roads.Open <cartella>      apre un dataset di strade (python run.py build-roads)
geo.Roads.Enable <0|1>         strade, ferrovie e piste sul terreno
geo.Roads.Style <realistico|mappa>  colori veri o da carta stradale (per l'allineamento)
geo.Roads.Resolution <b> [f]   pixel per tile; f per il livello piu' profondo del terreno
geo.Roads.Budget <MB>          memoria video per le strade
geo.Roads.Strength <0..1>      quanto si vedono sopra la foto
geo.Roads.3D <0|1>             strade 3D vicino alla camera (default 1)
geo.Roads.3DLevels <1..3>      su quanti livelli di terreno fini (portatile 1, workstation 2)
geo.Terrain.Debug <0|1>        overlay del terreno (con la riga delle transizioni)
geo.Terrain.Morph <secondi>    durata delle transizioni quando la geometria si affina (0.6; 0 = di colpo)
geo.Roads.Debug <0|1>          overlay delle strade
geo.Roads.Stats                statistiche delle strade

geo.Hud <0|1>                  stampe della posizione a destra (lat, lon, quota, s.l.m., dal suolo, rotta, vento, meteo)
geo.Water.Demo <q> <o|-> <a> [s|-]  terreno, ortofoto, acqua (e strade), in un colpo, sopra l'acqua
geo.Water.Open <cartella>      apre un dataset d'acqua (python run.py build-water); il terreno si rifa' scavato
geo.Water.Enable <0|1>         acqua e scavo (spenta: il terreno torna quello del DEM)
geo.Water.Debug <0|1>          overlay dell'acqua: superfici, attese, vento, mare
geo.Water.Stats                statistiche dell'acqua
geo.Weather.Wind <m/s> [gradi] [raffiche]  il vento (gradi DA CUI soffia); senza argomenti dice quello attuale
geo.Weather.Rain [mm/h] [copertura] [km]   pioggia (Snow: neve, Hail: grandine, Precipitation: secondo la quota)
geo.Weather.Temperature <gradi C al mare>  dove la pioggia diventa neve; geo.Weather.Clear: sereno
geo.Weather.Storm              temporali con i fulmini; geo.Weather.Strike 1500: un fulmine davanti a te
geo.Weather.Clouds <0..1> [base] [spessore]  i cumuli (off: niente nuvole); quelle di pioggia vengono da sole
geo.Weather.Ice 1 [quota]      ghiaccio sul suolo; geo.Weather.HailGround 8 3: grandine posata attorno a te
geo.Weather.Breezes <0|1>      le brezze dal sole (di mare, di pendio, di valle); BreezeStrength <0..3>: quanto forti
geo.Weather.Debug <0|1>        overlay del meteo: vento, precipitazione, nuvole
geo.Vegetation.Demo <q> <o|-> <v> [a|-]  terreno, ortofoto, vegetazione (e acqua), 250 m sopra il centro
geo.Vegetation.Open <cartella> apre un dataset di vegetazione (geoworld build-vegetation)
geo.Vegetation.Density <0..4>  quanti alberi (1 = come in natura); Radius <m>: fin dove (2500)
geo.Vegetation.Shadows <0|1|2> ombre: nessuna, i vicini, tutti; FlipWinding: se li vedi dal di dentro
geo.Vegetation.CreateModels    (editor) gli otto modelli Nanite della libreria; ReloadModels: rileggerla
geo.Vegetation.Debug <0|1>     overlay: celle per banda, alberi per specie; Stats: in console
geo.Buildings.Demo <q> <o|-> <e> [v|-]  terreno, ortofoto, edifici (e vegetazione), 300 m sopra la zona piu' fitta
geo.Buildings.Open <cartella>  apre un dataset di edifici (geoworld build-buildings)
geo.Buildings.Radius <m>       fin dove ci sono edifici (6000); Shadows <0|1|2>: ombre
geo.Buildings.ReloadLandmarks  rilegge la libreria dei monumenti (Project Settings > Plugins > GeoWorld - Edifici)
geo.Buildings.Debug <0|1>      overlay: celle per banda, edifici, triangoli, monumenti; Stats: in console
geo.Sky.Demo [velocita']       un giorno intero di corsa, da prima dell'alba, con l'overlay
geo.Sky.Time <HH:MM> [data]    l'ora locale (e il giorno); senza argomenti dove sono sole e luna
geo.Sky.Speed <x>              0 fermo, 1 orologio, 60 un minuto al secondo; geo.Sky.Now: l'ora vera
geo.Sky.NightExposure <stop>   quanto e' scura la notte (-2); MoonLight <rapporto>: quanto illumina la luna
geo.Sky.Enable <0|1>           il cielo muove il sole del livello (0: tutto torna com'era)
geo.Sky.Catalog <file|off>     le stelle vere (geoworld build-stars); Planets: dove sono i pianeti
geo.Sky.LookAt <astro>         gira la camera: sole, luna, polare, venere, marte, giove, saturno...
geo.Lights.Demo [HH:MM]        i lampioni: la sera (22:00), orologio fermo, overlay (serve geo.Roads.Open)
geo.Lights.Force <auto|on|off> la fotocellula, o sempre accesi/spenti; Count <n>: le luci vere (48)
geo.Entities.Listen [nome]     in ascolto della memoria condivisa (fuori: geoworld demo-entities); Stop: tutto via
geo.Entities.List [n]          sorgenti ed entita' piu' vicine; Follow <nome|off>: la camera del Play le segue
geo.Entities.Blend <s>         il rientro morbido (0,4); Models <file|default>: la tabella dei modelli a caldo
geo.Entities.ModelFolder <dir> la cartella dei modelli (.flt, .obj), anche fuori dal progetto; ReloadModels: rilegge
geo.Entities.ModelInfo <file>  cosa c'e' in un modello: misure, DOF, switch, texture trovate e no
geo.Entities.Dof <entita'> ... muove una parte (senza dof: l'elenco); Switch <entita'> <switch> <maschera>
geo.Entities.Animation <e> [a] un'animazione del file (glTF): loop|once, velocita'; stop, reset; senza: l'elenco
```

Se hai un dataset e vuoi vedere subito qualcosa, il comando e'
`geo.Terrain.Demo <cartella>`: fa tutto, dalla apertura del dataset al terreno
a schermo.

---

## 3. Il tuo database da 200 GB

Verificato con GDAL 3.8 quali formati sono leggibili.

| Cartella | Estensione | Cosa e' | Verdetto |
|---|---|---|---|
| Elevation | `.dt2` | **DTED livello 2** | **usalo** |
| Imagery | `.ECW` + `.eww` + `.prj` | immagini compresse ERDAS | serve un driver, vedi sotto |
| Models | `.flt` | ambiguo, vedi sotto | fuori dalle Fasi 1-6 |
| SourceData | `.shp .shx .dbf .prj` | shapefile (vettoriale) | fuori dalle Fasi 1-6 |

### Elevation `.dt2` — va benissimo, provato

DTED2 e' 1 arcosecondo (~30 m), int16, nodata `-32767`, orizzontale WGS84,
**verticale MSL, che per DTED significa EGM96**.

Ho generato un DTED2 sintetico e ci ho fatto girare la pipeline completa:
livello 13 scelto in automatico, 2.906 tile, `verify` pulito. Il comando e':

```bat
python run.py build -i "D:\db\Elevation\**\*.dt2" -o dataset\italia ^
    --vertical-crs EPSG:5773 --name "DTED2"
```

**`--vertical-crs EPSG:5773` non e' opzionale**: il default e' EGM2008, giusto
per TINITALY e Copernicus, sbagliato per DTED. Sbagliarlo introduce fino a un
paio di metri di errore verticale — poco, ma sistematico e inutile.

Nota: `.dt2` e' spesso organizzato in `dted/e012/n41.dt2`. Se il glob ricorsivo
non funziona, passa piu' pattern: `-i "D:\db\Elevation\*\*.dt2"`.

Risoluzione equivalente al Copernicus GLO-30, quindi tre volte piu' grossolano
di TINITALY. Se il tuo obiettivo resta l'Italia a 10 m, TINITALY resta la scelta
migliore; il `.dt2` va benissimo per andare avanti subito e per l'estero.

### Imagery `.ECW` — serve una conversione

ECW e' un formato proprietario: GDAL puo' leggerlo solo se compilato con l'SDK
ERDAS, che per licenza **non e' incluso nelle build conda-forge**. Nella build
che ho qui il driver non c'e'. Controlla la tua:

```bat
gdalinfo --formats | findstr /I ecw
```

* **Se compare**, sei a posto: la Fase 6 lo leggera' direttamente.
* **Se non compare**, converti una volta sola in GeoTIFF o COG con uno
  strumento che sappia leggere ECW (QGIS con build ECW, il visualizzatore
  gratuito ERDAS, o GDAL compilato con l'SDK). E' un passaggio da fare una
  volta, non a ogni build.

`.eww` e' il world file (georeferenziazione) e `.prj` la proiezione: vanno
tenuti a fianco del `.ECW`, GDAL li legge da soli.

### Models `.flt` — probabilmente non quello che sembra

`.flt` ha due significati e vanno distinti prima di fare qualunque cosa:

1. **OpenFlight** — formato di modelli 3D per simulazione visiva. Data la
   cartella "Models" e la struttura del database (Elevation / Imagery / Models /
   SourceData, tipica dei database di simulazione), **e' quasi certamente
   questo**;
2. **ESRI float grid** — raster binario, sempre accompagnato da un `.hdr`.

Come distinguerli: se a fianco c'e' un `.hdr` e' un raster; altrimenti apri il
file con un editor esadecimale e guarda i primi byte — OpenFlight comincia con
un record di intestazione `db`.

Se e' OpenFlight: sono edifici, alberi, oggetti di scena, veicoli. Ne' GDAL ne'
Unreal li leggono nativamente; **GeoWorld si'**, dal primo pezzo dei modelli
(`docs/modelli-design.md`, `docs/modelli-verifica.md`): `geomodel_info` per
guardarci dentro, `geo.Entities.ModelFolder` e le regole `file` della tabella
dei modelli per darli alle entita'.

### SourceData `.shp` — utile, ma dopo

Shapefile: dati vettoriali (strade, costruzioni, coste, idrografia). GDAL/OGR li
legge senza problemi. Non servono per il terreno; serviranno se vorrai strade,
maschere d'acqua o confini disegnati sopra.

---

## 4. Issue aperte

### #1 — Jitter sui cubi di verifica (Fase 1)

Gli spigoli tremolano quando la camera si muove, su tutti i cubi. Un bug reale
e' stato trovato e corretto (`UGeoreferenceSubsystem` non era legato a nessun
mondo, quindi il rebasing non partiva mai), **ma il sintomo persiste**.

Nessuno ha ancora riportato l'output di `geo.Diag`, che e' esattamente lo
strumento per distinguere le tre cause possibili:

1. `Tick eseguiti: 0` -> il tick non gira, il rebasing non puo' funzionare;
2. distanza dall'origine oltre soglia -> il rebase non scatta;
3. coordinate piccole e corrette -> **e' l'antialiasing temporale**. TSR e' il
   default di UE5 e su uno spigolo netto senza texture contro il cielo vuoto
   produce esattamente questo sintomo. Verifica in cinque secondi con
   `r.AntiAliasingMethod 0`: se sparisce, la geodesia non c'entra.

La mia ipotesi, non verificata, e' la 3. La Fase 5 e' stata scritta comunque,
perche' bloccarla su una issue senza dati non avrebbe prodotto informazione: se
il jitter e' TSR, riguarda ogni geometria e non la mesh. Resta pero' vero che
**finche' non e' chiusa non si possono valutare le finiture visive** del
terreno: un bordo che balla puo' essere antialiasing o precisione, e i due casi
si correggono in posti opposti.

### #2 — `build` "non funziona ancora bene"

Segnalato senza dettagli, quindi non diagnosticato. Quando ci torni, servono:

* il comando esatto;
* l'output completo dello stadio 1 (bbox, formato, **risoluzione sul terreno**,
  livello consigliato);
* l'output di `python run.py check-env`.

Cose gia' viste e corrette, da escludere per prime:

* risoluzione letta nelle unita' del CRS invece che in metri (dava livello 24);
* `_work/` di un tentativo fallito che lascia uno stato incoerente: **cancellala
  prima di rilanciare** dopo un errore;
* griglia geoidica assente, che fa fallire lo stadio 2.

---

## 5. Le invarianti da non rompere

Sono le decisioni su cui poggia tutto il resto. Cambiarne una significa toccare
piu' fasi contemporaneamente.

| Invariante | Perche' |
|---|---|
| **La posizione ECEF e' l'unica autorita'**, quella in unita' Unreal e' sempre derivata | Non si compone mai una trasformazione con la precedente, quindi il rebasing non accumula deriva. Misurato: 1000 rebase, 1.2e-10 m |
| **1 unita' Unreal = 1 cm, convertito in un punto solo** | `GeoUnits.h` + `FGeoreference`. Imposto dai tipi (`FEcef` in metri vs `FVector` in cm) e da `CheckSourceDiscipline.sh` |
| **Assi North->X, East->Y, Up->Z** | ENU e' destrorso, Unreal sinistrorso: serve una riflessione. Scambiare North/Est la fornisce e in piu' fa coincidere lo yaw con l'azimuth della bussola |
| **Tile 129x129 registrate sui nodi** | Il post 128 E' il post 0 della tile adiacente: le giunzioni sono esatte per costruzione, non "quasi" |
| **Quote ellissoidiche ovunque** | Il motore lavora sull'ellissoide. Le quote ortometriche del sorgente sono convertite una volta sola, nella pipeline |
| **I vertici delle mesh in frame NEU locale alla tile, in metri** (Fase 5) | Tiene i float piccoli: misurato 0.0001 m al livello 14, contro i 64 cm che si avrebbero in coordinate mondo. NEU e non ENU perche' ENU e' destrorso e `ToQuat()` su una riflessione restituisce spazzatura **senza errore** |
| **Un rebase non rigenera geometria**, cambia solo le trasformazioni | E' la ragione per cui il frame locale esiste. Un provider che ricostruisse le mesh a ogni rebase vanificherebbe la Fase 1 |
| **Nessun I/O sul game thread** | Una lettura sfortunata costa piu' di un frame intero |
| **La cache e' solo del game thread** | Niente lock nel percorso caldo. I worker consegnano via coda MPSC |

---

## 6. Mappa del codice

```
Plugins/GeoWorld/Source/
  GeoCore/        geodesia, georeferenziazione, rebasing        [Fase 1]
    Public/Geo/       C++ PURO, zero Unreal, testabile senza motore
    Public/Georeference/  ponte verso FVector/FQuat, subsystem, componenti
  GeoTiles/       formato tile, dataset, loader, cache          [Fase 3]
    Public/Tiles/     C++ PURO: TileKey, TilingScheme, TileFormat, TileCache
    Public/Streaming/     FGeoTileDataset, UGeoTileStreamingSubsystem
    TestData/         vettori di riferimento generati da Python
  GeoRender/      quadtree, LOD, mesh, terreno, ortofoto        [Fasi 4-6]
    Public/Imagery/   C++ PURO: ImageryMapping.h, il ritaglio delle UV
                      + UGeoImagerySubsystem, che veste le tile
    Public/Quadtree/  C++ PURO: bounding volume, frustum, orizzonte, selezione
    Public/Mesh/      C++ PURO: TileMesh.h, da 129x129 quote a vertici e gonne
    Public/Lod/       UGeoQuadtreeSubsystem, overlay e disegno della selezione
    Public/Terrain/   IGeoTerrainMeshProvider, provider DynamicMesh, subsystem
    Public/Roads/     strade: rasterizzatore e strade 3D (puri) + subsystem [Fase 8]
    Public/Water/     acqua: scavo, mesh, onde, texture (puri) + subsystem [Fase 9]
    Public/Weather/   vento, precipitazione, fulmini, nuvole: WindField.h, Precipitation.h, Lightning.h,
                      Clouds.h, GroundHail.h (puri), CloudShader.inl e GroundShader.inl (HLSL e C++),
                      FGeoPrecipitationRenderer, FGeoLightningRenderer, FGeoCloudRenderer,
                      FGeoHailMap + UGeoWeatherSubsystem [meteo]
    Public/Vegetation/ alberi: TreePlacement.h, TreeMesh.h, VegetationCells.h (puri),
                      VegetationShader.inl (HLSL e C++) + UGeoVegetationSubsystem [Fase 11]
    Public/Mesh/GroundCells.h  celle, bande, firma, terreno disegnato: alberi ed edifici
    Public/Buildings/ edifici: BuildingMesh.h (puro), BuildingShader.inl (HLSL e C++),
                      UGeoBuildingsSubsystem, UGeoBuildingSettings (i monumenti) [Fase 10]
    Public/Sky/       il giorno e la notte: Astronomy.h, DayLight.h (puri), NightSkyShader.inl
                      (HLSL e C++), UGeoSkySubsystem, UGeoSkySettings [Fase 12]
    GeoPositionHudSubsystem   le stampe della posizione                   [Fase 9]
  GeoEntities/    le entita' che arrivano da fuori               [Fase 7]
    Public/Entities/  C++ PURO: stato, frame (le tre trappole), estrapolazione e rientro,
                      tempo, registro, modelli, formato della memoria condivisa
    Public/Sources/   IGeoEntitySource e la coda MPSC; Private/Sources: la memoria e il thread
    Public/Models/    C++ PURO: il modello (ModelData), OpenFlight, OBJ, glTF (con Json.h), SGI,
                      la ricerca delle texture, il rig (assi dell'attore, parti, DOF, parti
                      animate, switch, LOD, animazioni)
    Private/ModelLibrary/  i modelli letti su un thread di lavoro; mesh, texture, materiali
    GeoEntitySubsystem, GeoEntitySettings   registro, attori (con le parti), suolo, nomi, camera
  GeoWorldEditor/ i materiali costruiti da codice (geo.Imagery.CreateMaterial)

  Tools/StandaloneTests/   test C++ senza Unreal (CMake)
  Tools/CheckSourceDiscipline.sh     7 regole di disciplina
  Tools/CheckShadowedParameters.py   parametri che nascondono membri
  Tools/CheckModuleExports.py        simboli invisibili fra moduli (DLL)
  Tools/CheckUnityCollisions.py      la build unity: nomi che si scontrano, globali nascosti, include mancanti
  Tools/CheckEngineMacroNames.py     nomi che in Unreal o in windows.h sono macro (PI, check, near...)
  Tools/CheckOwnApiCalls.py          metodi inesistenti sulle nostre classi
  Tools/ListConsoleCommands.py       docs/comandi-unreal.md dai comandi nel codice

Pipeline/         pipeline dati Python + GDAL                   [Fase 2]
  geoworld/       tiling, tileformat, geoid, raster, tilecut, fetch, cli
  tests/          32 test, con sorgente sintetico

docs/             programma.md, dati.md, consegna.md (questo),
                  fase1-*.md, fase2-*.md, issues-aperte.md
```

**Le cartelle pubbliche hanno nomi univoci per modulo** (`Georeference`,
`Streaming`, `Lod`) e non si chiamano tutte `Unreal`. Con tre cartelle omonime
sui percorsi di inclusione, `#include "Unreal/X.h"` diventa ambiguo e
IntelliSense ci si perde: e' costato un giro di compilazione.

**La regola dei due strati**, in due parti:

1. sotto `Public/Geo`, `Public/Tiles`, `Public/Quadtree` e `Public/Mesh` non
   entra **nessun** include di Unreal;
2. quegli strati sono **header-only**. Non e' stile: in Unreal ogni modulo e'
   una DLL, e un simbolo definito in un `.cpp` non e' visibile agli altri moduli
   se non viene esportato con la macro API del modulo. Esportarlo
   significherebbe pero' mettere una macro del motore dentro lo strato che per
   definizione non deve sapere di stare dentro Unreal — proprio la perdita che
   la separazione esiste per evitare. Header-only risolve alla radice, e su
   funzioni matematiche di poche righe non costa niente.

Sotto `Public/Geo` e `Public/Tiles` non entra nessun include di Unreal. Cosi' quel codice si compila e si testa in un
secondo con un normale `g++`, invece che aprendo l'editor. Non e' purismo: e'
il motivo per cui la Fase 1 e la Fase 3 sono verificate numericamente pur non
essendo mai state compilate nel motore. `CheckSourceDiscipline.sh` lo impone.

---

## 7. Come continuare: oltre le sei fasi

Le sei fasi del programma iniziale sono fatte. Quello che segue e' l'elenco
onesto di cio' che manca, in ordine di quanto si fa sentire.

**1. La issue #1 sul jitter.** E' l'unica cosa aperta che riguarda la
correttezza e non la resa. Finche' non e' chiusa non si possono giudicare le
finiture visive. Serve l'output di `geo.Diag`.

**1b. Verificare la residenza e tarare i default.** `docs/residenza-verifica.md`,
sezione 8: memoria per mesh, costo di rimostrare una mesh nascosta, durata del
riscaldamento. Poi il passo naturale successivo: **costruire le mesh su un thread
di lavoro**. Il precarico ne nasconde il costo ma non lo toglie.

**2. Mipmap sulle ortofoto.** Senza, a viste radenti il terreno sfarfalla. La
soluzione e' scriverli nel file (il formato ha gia' il byte del tipo di payload
e si presta) e caricarli tutti in `UTexture2D::CreateTransient`, che accetta un
numero di mip.

**3. Un secondo provider di mesh.** Oggi ogni tile e' un
`UDynamicMeshComponent` con la propria material instance: un draw call per
tile. Con qualche centinaio di tile diventa il collo di bottiglia. Il rimedio e'
un `FPrimitiveSceneProxy` custom con un atlante di texture, ed e' esattamente il
motivo per cui esiste `IGeoTerrainMeshProvider`: si scrive una seconda
implementazione e non si tocca nient'altro.

**4. BC1 per le ortofoto.** Otto volte meno memoria video e nessuna
decodifica. Serve un encoder nella pipeline, che ne' GDAL ne' Pillow forniscono.

**5. Dissolvenza fra livelli di immagine.** Oggi il passaggio e' uno stacco
netto.

**6. I dati vettoriali del tuo database** (le `.shp` in SourceData). Strade,
edifici, confini: sono la fase che il programma iniziale non aveva previsto e
che cambierebbe di piu' l'aspetto del risultato.

---

## 8. Cosa e' stato deciso nelle Fasi 5 e 6, in breve

Se riapri il codice fra sei mesi, questi sono i tre punti che sembrano
arbitrari e non lo sono. Le motivazioni estese sono in `docs/fase5-design.md`.

* **I vertici sono in un frame NEU locale alla tile, in metri — non ENU.** ENU
  e' destrorso, Unreal e' sinistrorso: una mesh in ENU richiederebbe una
  trasformazione del componente con determinante -1, e `FMatrix::ToQuat()` su
  una riflessione non fallisce, restituisce silenziosamente spazzatura. Il
  terreno comparirebbe specchiato. *(La versione precedente di questo documento
  suggeriva ENU: era sbagliato, e questa e' la correzione.)*
* **Un rebase non rigenera nessun vertice**, cambia solo le trasformazioni dei
  componenti (`RefreshTransforms`). E' l'incasso di tutto il lavoro della
  Fase 1, ed e' verificabile a video: dopo `geo.Rebase`, `Questo frame` resta
  `+0 -0`.
* **Le gonne servono solo fra livelli diversi.** Fra tile dello stesso livello
  le crepe non esistono per costruzione (overlap di 1 post), e i test lo
  misurano: 129 vertici di bordo coincidenti a 0.0001 m in ECEF, pur essendo le
  due tile costruite in frame locali diversi. Profondita' = passo del livello x
  111132 x 8, cioe' 152.6 m al livello 13, raddoppiando per livello.

### Fase 6

* **Due piramidi separate, un solo schema di tiling.** Separate perche'
  risoluzione, cadenza di aggiornamento e payload non hanno niente in comune;
  stesso tiling perche' cosi' la tile (L,X,Y) di terreno e quella di immagine
  coprono lo stesso rettangolo, e nel caso normale il drappeggio non richiede
  nessun calcolo.
* **I pixel sono registrati sulle AREE, i post delle quote sui NODI.** 256x256
  pixel coprono il rettangolo senza sovrapposizione. Duplicare una colonna sul
  bordo, per analogia con i post, produrrebbe una striscia disegnata due volte
  che sfarfalla. E 256 = 2 x 128 fa si' che l'immagine di livello L abbia la
  risoluzione al suolo del terreno di livello L+1.
* **Quando l'immagine giusta non c'e' si usa l'antenato**, con offset e scala in
  aritmetica intera. Con d = 0 la formula degenera nel caso normale: non e' un
  ramo separato. E si chiede sempre quella giusta, altrimenti resterebbe
  grossolana per sempre.
* **Offset e scala stanno in un parametro del MATERIALE, non nelle UV della
  mesh.** Scriverli nei vertici obbligherebbe a riscrivere 17.157 coordinate
  ogni volta che una tile si affina, cioe' proprio mentre ci si muove.
* **La cache e' diventata un template** (`TTileCache<Payload>`) e il pool di
  thread e' stato estratto in `FGeoLoaderPool`. Il pool si condivide, il
  lavoro no: come si legge e si interpreta un file dipende dal payload, e una
  classe base che provasse a condividerlo avrebbe un metodo virtuale per ogni
  differenza. **Attenzione**: oggi `FGeoLoaderPool` lo usa solo lo streaming
  delle ortofoto; quello delle quote ha ancora il pool interno della Fase 3.
  Migrarlo e' il primo lavoro di pulizia da fare.

Limitazioni note, lasciate aperte di proposito:

* ~~la mesh si costruisce sul game thread~~: **spostata sui thread di lavoro**
  dopo la prima prova su Torino (`docs/prova-torino.md`, sezione 6). Sul game
  thread resta la consegna, 4 mesh per frame;
* le normali ai bordi usano differenze unilaterali: possibile cucitura di
  illuminazione, geometria comunque continua;
* `bFlipWinding` ha un default scelto senza mai aver visto lo schermo. Se il
  terreno e' invisibile dall'alto, `geo.Terrain.FlipWinding 0` e poi si cambia
  il default in `FTileMeshParameters`;
* le ortofoto non hanno trasparenza sulle tile parziali, e ogni tile ha la
  propria texture e la propria material instance. Le **mipmap** ci sono dalla
  prima prova su Torino.

---

## 9. Riferimenti rapidi

| Cosa | Dove |
|---|---|
| Manuale di studio: tutto il progetto spiegato, capitolo per capitolo | `docs/manuale/00-indice.md` |
| Residenza: cosa tenere pronto, design e motivazioni | `docs/residenza-design.md` |
| Prima prova su Torino: mosaico, prestazioni, tutta Italia | `docs/prova-torino.md` |
| Seconda prova: troppi triangoli, i numeri delle manopole | `docs/prova-torino-2.md` |
| Terza prova: flash, popping, nuvole | `docs/prova-torino-3.md` |
| Verifica della residenza in Unreal | `docs/residenza-verifica.md` |
| Programma delle sei fasi | `docs/programma.md` |
| Da dove vengono i dati, licenze, ortofoto | `docs/dati.md` |
| Design e motivazioni Fase 1 | `docs/fase1-design.md` |
| Verifica Fase 1 | `docs/fase1-verifica.md` |
| Design e motivazioni Fase 2 | `docs/fase2-design.md` |
| Verifica Fase 2 | `docs/fase2-verifica.md` |
| Design e motivazioni Fase 3 | `docs/fase3-design.md` |
| Verifica Fase 3, con la demo visiva | `docs/fase3-verifica.md` |
| Design e motivazioni Fase 4 | `docs/fase4-design.md` |
| Verifica Fase 4, con la demo visiva | `docs/fase4-verifica.md` |
| Design e motivazioni Fase 5 | `docs/fase5-design.md` |
| Verifica Fase 5, con la demo visiva | `docs/fase5-verifica.md` |
| Verifica Fase 6, con la demo visiva | `docs/fase6-verifica.md` |
| Design Fase 7 (entità, protocolli) | `docs/fase7-design.md` |
| Design e verifica dei modelli dai file (OpenFlight, OBJ; la scaletta di articolazioni, termica, collisioni, danno) | `docs/modelli-design.md`, `docs/modelli-verifica.md` |
| Design e motivazioni Fase 6 | `docs/fase6-design.md` |
| Design e verifica Fase 8 (strade) | `docs/fase8-design.md`, `docs/fase8-verifica.md`, `docs/strade-3d.md` |
| Design e verifica Fase 9 (acqua, mare aperto, stampe della posizione) | `docs/fase9-design.md`, `docs/fase9-verifica.md` |
| Design e verifica del vento | `docs/vento-design.md`, `docs/vento-verifica.md` |
| Design e verifica di pioggia, neve, grandine | `docs/meteo-design.md`, `docs/meteo-verifica.md` |
| Design e verifica della vegetazione | `docs/vegetazione-design.md`, `docs/vegetazione-verifica.md` |
| Design e verifica degli edifici | `docs/edifici-design.md`, `docs/edifici-verifica.md` |
| Design e verifica del giorno e della notte | `docs/cielo-design.md`, `docs/cielo-verifica.md` |
| Tutti i comandi della console di Unreal | `docs/comandi-unreal.md` (generato dal codice) |
| Issue aperte | `docs/issues-aperte.md` |
| Uso della pipeline, installazione Windows | `Pipeline/README.md` |

Numeri utili da tenere a mente:

| | |
|---|---|
| Una tile | 66.596 byte esatti, a qualunque livello |
| ULP di un float a distanza del geocentro | 64 cm |
| ULP di un float entro 10 km dall'origine | 0.625 mm |
| Ondulazione del geoide in Italia | +42 .. +52 m |
| Livello nativo TINITALY (10 m) | 14 |
| Livello nativo DTED2 / Copernicus (30 m) | 13 |
| Italia a livello 14 | ~4x10^5 tile, ~35 GB |
| Una mesh di tile | 17.157 vertici, 33.792 triangoli, 0.91 MB |
| Una tile di ortofoto | 256x256, 15-25 KB su disco, 256 KB in memoria video |
| Livello nativo Sentinel-2 (10 m) | 13 (le immagini sono il doppio piu' fini del terreno) |
| Profondita' della gonna al livello 13 | 152.6 m (raddoppia per livello) |
| Una tile d'acqua `.gwa` | 129x129 superficie e fondale + raster 256x256 (4 piani); 1-60 KB su disco, ~0,4 MB in memoria |
| Mare completamente sviluppato | Hs = 0,21 U²/g: 8 m/s -> 1,4 m, 15 m/s -> 4,8 m; onda di picco 53 m a 8 m/s |
