# I modelli delle entità — decisioni, motivazioni e scaletta

> Il seguito della Fase 7 (`docs/fase7-design.md`): le entità arrivano, si
> muovono, ma sono scatole. Qui diventano **modelli veri**, letti da una
> cartella fuori dal progetto, con le loro parti mobili, e poi con quello che
> serve a una simulazione: la temperatura (per i sensori), le collisioni, il
> danno. La sezione 11 è la scaletta: ogni pezzo si verifica prima del
> successivo. Il racconto per chi impara: `docs/manuale/21-modelli.md`; come
> provarlo: `docs/modelli-verifica.md`.

---

## 1. Cosa si chiede

1. **Caricare i modelli dall'esterno**, anche a gioco avviato, dando una
   cartella fuori dal progetto: `.flt`, `.obj`, `.fbx`, `.ive` e altri, con le
   loro texture.
2. **Parti articolate**: piloni, cavi, missili, torrette, carrelli, rotori;
   **animabili** con curve, con i DOF dei modelli, con file di animazione.
3. **Collisioni**, e il **danno** che ne viene.
4. Una **simulazione termica** delle entità: serve ai sensori (IR) che
   verranno dopo.
5. Altro che serva: sezione 10.

---

## 2. L'osservazione che regge tutto (di nuovo)

È la stessa della Fase 7. I formati sembrano tanti mondi; il contenuto è uno:

```
un albero di nodi
  ogni nodo: una trasformazione, e forse della geometria
  alcuni nodi si MUOVONO (DOF), altri si ACCENDONO e si SPENGONO (switch,
  livelli di dettaglio, sequenze)
la geometria: triangoli, normali, coordinate di texture, colori, materiali
```

Quindi: **una** rappresentazione interna del modello (`Models/ModelData.h`) e
un **lettore per formato** che la riempie, come gli adattatori dei protocolli.
Sopra la rappresentazione, tutto il resto (le parti che si muovono, la
temperatura, le collisioni, il danno) è scritto una volta sola e vale per
tutti i formati.

E una seconda separazione, la stessa del registro e degli attori: **il modello**
(la forma, letta una volta, condivisa da tutte le entità dello stesso tipo) e
**lo stato del modello** in un'entità (quanto è girata la torretta, quale
pezzo è rotto, quanto è calda la marmitta), che è per entità e cambia a ogni
frame.

---

## 3. I formati: quali si leggono, quali si convertono

| Formato | Che cos'è | Aperto? | Qui |
|---|---|---|---|
| **OpenFlight** `.flt` | lo standard dei database di simulazione visiva (Presagis Creator): gerarchia, **DOF**, **switch**, **LOD**, sequenze, riferimenti esterni, palette di texture e materiali, codici IR | **sì**, specifica pubblicata | **letto direttamente**, a runtime (M1) |
| **Wavefront** `.obj` + `.mtl` | geometria statica e materiali semplici, testo | sì | **letto direttamente** (M1) |
| **glTF 2.0** `.gltf`, `.glb` | il formato aperto moderno: gerarchia, materiali PBR, **animazioni**, scheletri | sì (Khronos) | **letto direttamente** (M2): è il ponte per tutto il resto |
| **FBX** `.fbx` | Autodesk, il più diffuso fra i modellatori | **no**: binario chiuso, si legge solo con l'FBX SDK, che nel gioco impacchettato non c'è | **convertito** in glTF (M2) |
| **OpenSceneGraph** `.ive`, `.osgb`, `.osg`, `.osgt` | il formato interno di OSG: `.ive` è la serializzazione binaria delle sue classi C++ | **no**: nessuna specifica, cambia con la versione di OSG; lo legge solo OSG | **convertito** con `osgconv` (di OSG) in `.flt` (conserva DOF, switch, LOD) (M2) |
| 3DS, DAE (Collada), LWO, STL, PLY, BLEND... | vari | vari | **convertiti** in glTF (M2) |

**Perché leggere direttamente, e non importare nel progetto.** L'importatore
di Unreal (Interchange, FBX) esiste solo nell'editor e crea asset nel
progetto: niente cartella esterna, niente gioco impacchettato. Un IG deve
poter ricevere un modello nuovo in una cartella e usarlo **senza ricompilare
né riaprire il progetto**. Quindi i formati aperti si leggono a runtime con
codice nostro, nello strato puro (testato senza Unreal), su un thread di
lavoro; la mesh di Unreal si costruisce dopo, sul game thread, come per gli
alberi (`bFastBuild`, funziona anche impacchettato).

**Perché convertire i formati chiusi, e non leggerli.** FBX si può leggere solo
con l'FBX SDK (licenza Autodesk, e nel gioco impacchettato non c'è); `.ive` lo
sa leggere solo OSG, e non esiste una descrizione del formato da cui scrivere
un lettore. Scriverne uno a tentativi è lavoro enorme che si rompe alla
prossima versione. La conversione è un passo **una volta sola**, fuori da
Unreal, con gli strumenti di chi il formato l'ha fatto: `osgconv` per OSG,
FBX2glTF o Blender per FBX. Diventerà un comando della pipeline
(`geoworld convert-models`) che li usa se ci sono e dice cosa manca se non ci
sono. Per chi preferisce, resta la strada dell'editor: importare l'FBX come
asset (con l'importatore di Unreal, il migliore per gli scheletri) e indicarlo
nella tabella dei modelli con il suo percorso `/Game/...`, che c'è già.

**Le texture.** PNG, JPEG, BMP, TGA, TIFF, DDS non compressi li decodifica
Unreal (`ImageWrapper`). I formati **SGI** (`.rgb`, `.rgba`, `.int`, `.inta`,
`.sgi`), i classici di OpenFlight, li legge un lettore nostro (puro, M1). I
percorsi scritti nei modelli sono spesso quelli della macchina di chi li ha
fatti (`D:\Modelli\Texture\f16.rgb`): si cercano in ordine così come sono,
accanto al modello, nella sua sottocartella `textures`, e per **nome** in tutta
la cartella dei modelli.

---

## 4. Le convenzioni (le trappole di questa fase)

Come nella Fase 7, i bug lunghi verranno da qui. Si convertono **in un punto
solo**, alla fine della lettura (`Models/ModelRig.h`), e ognuna ha il suo
test.

| | OpenFlight | OBJ (di solito) | glTF | Attore di GeoWorld |
|---|---|---|---|---|
| avanti | +Y | −Z | +Z | +X |
| alto | +Z | +Y | +Y | +Z |
| mano | destra | destra | destra | **sinistra** |
| unità | nell'intestazione (m, km, piedi, pollici, miglia) | non dette (metri) | metri | metri |
| origine delle UV | in basso | in basso | in alto | in alto |
| faccia davanti | antioraria | antioraria | antioraria | (B−A)×(C−A) verso fuori |

Tre conseguenze, da non dimenticare:

1. **Passare da destra a sinistra è una riflessione** (determinante −1): i
   triangoli vanno girati, altrimenti si vedono da dentro. Vale anche per le
   matrici con una scala negativa nei modelli (le ali simmetriche fatte
   "a specchio"): ogni pezzo con determinante negativo si gira.
2. **L'asse "avanti" di un modello non è garantito.** La convenzione del
   formato è un'abitudine, non una legge: molti modelli guardano altrove. La
   tabella dei modelli ha `yaw`, `up`, `forward`, `scale`, `offset` per regola.
3. **Gli angoli dei DOF di OpenFlight** sono matematici: l'imbardata positiva
   gira in senso **antiorario** visto dall'alto, al contrario della bussola e
   degli angoli di DIS e CIGI. Il passaggio fra i due sta nella tabella delle
   articolazioni (M3), non nel lettore.

---

## 5. Il modello e il "rig"

`ModelData.h` è fedele al file: l'albero dei nodi com'è, la geometria nelle
coordinate del formato. **Il rig** (`ModelRig.h`) è quello che si disegna:

- tutto in assi dell'attore e in metri, triangoli girati dove serve;
- i nodi che **non si muovono e non si spengono** (gruppi, oggetti, matrici)
  **spariscono**: la loro trasformazione si cuoce nei vertici. Un modello di
  OpenFlight ha spesso centinaia di gruppi; diventerebbero centinaia di
  componenti di Unreal, ognuno con il suo costo di disegno;
- restano **parti** solo dove serve: la radice, ogni **DOF** (una parte che si
  muove), ogni figlio di **switch**, di **LOD**, di **sequenza** (una parte che
  si accende e si spegne). Ogni parte ha le sue **sezioni**, una per
  materiale, e le **condizioni** per essere visibile (quale figlio di quale
  switch, a che distanza);
- il movimento di un DOF è `Prima · Moto(valori) · Dopo`: le due matrici fisse
  portano dal sistema del DOF a quello della parte madre, il moto (traslazione,
  rotazioni attorno agli assi del DOF, scala) è quello del file, con i suoi
  limiti.

In Unreal: un attore per entità, un componente per parte (`USceneComponent`
per il perno del DOF, `UStaticMeshComponent` per la geometria), una
`UStaticMesh` per parte **condivisa** fra tutte le entità con lo stesso
modello. Le texture e le mesh si creano una volta per modello.

---

## 6. Parti articolate e animazione (M3)

Una parte si muove per una di quattro ragioni. Tutte finiscono nello **stesso**
posto, i valori dei DOF dello stato del modello:

| Da dove | Esempio | Come |
|---|---|---|
| il **protocollo** | la torretta di un carro DIS, i flap di un aereo CIGI | DIS: i *parametri articolati* dell'Entity State PDU (tipo 4096 torretta, 4416 elevazione del cannone...). CIGI: *Articulated Part Control* (numero della parte, spostamenti, angoli). Una **tabella delle articolazioni** per modello dice quale numero va a quale DOF, con quale segno |
| una **curva** | il carrello che scende in 8 s, un portellone | chiavi (tempo, valore) con interpolazione a gradino, lineare o cubica (Hermite); una curva per DOF e asse; in un file accanto al modello o nella tabella |
| la **fisica semplice** dell'entità | rotore che gira con i giri, ruote che rotolano con la velocità, eliche, cingoli | regole procedurali: angolo += velocità / raggio × dt |
| un **file di animazione** | una sequenza fatta nel modellatore | le animazioni di glTF (canali traslazione/rotazione/scala sui nodi); quelle di FBX passano per glTF; le **sequenze** di OpenFlight (gruppi animati: i fotogrammi si accendono a turno) |

**I cavi.** Un cavo fra due punti (le linee elettriche fra due piloni, un cavo
di traino, il filo di un missile filoguidato) è una **catenaria**:
`z = a cosh(x/a)`, con `a` = tensione orizzontale / peso al metro. Dati i due
estremi e la lunghezza (o la freccia), `a` si trova con qualche iterazione di
Newton; il cavo si ridisegna quando un estremo si muove. Puro, testabile (la
freccia di una campata da 300 m, la simmetria, la lunghezza).

**I carichi esterni (missili, serbatoi).** Un modello ha dei **punti di
attacco** (le stazioni sotto le ali); un carico è un altro modello agganciato
lì. Quando parte (DIS: una nuova entità munizione; CIGI: il comando
dell'host; o un nostro evento) si **stacca**: diventa un'entità propria,
**locale** (la simuliamo noi: balistica, o una guida semplice), con il suo
motore caldo (sezione 9) e la sua scia.

---

## 7. Collisioni (M5)

**Chi fa cosa.** In un simulatore distribuito la dinamica la possiede l'host:
l'IG non fa rimbalzare gli aerei. All'IG si chiede di **accorgersi** e di
**dirlo**: CIGI ha proprio queste richieste (segmenti e volumi di collisione,
quota del terreno sotto un punto — HAT/HOT —, linea di vista — LOS —) e le
risposte da mandare indietro. La fisica vera serve solo a quello che
simuliamo noi: i carichi staccati, i detriti del danno.

**Decisioni.**

- **Le forme di collisione** per parte: scatole, sfere, capsule. Dal file
  (OpenFlight ha i volumi di contenimento), da un descrittore accanto al
  modello, o fatte da sole (la scatola orientata di ogni parte). Seguono le
  parti: una torretta girata ha la sua scatola girata.
- **Il test** in due tempi, come sempre: prima chi è vicino a chi (una griglia
  nello spazio locale attorno alla camera), poi le forme vere (scatola contro
  scatola con gli assi separatori, sfera, capsula, segmento contro tutto).
- **Il terreno**: un segmento contro la superficie DISEGNATA (la stessa delle
  auto appoggiate e degli alberi), con la quota del suolo campionata lungo il
  segmento. Gli edifici dopo, con le loro sagome.
- **Il risultato** è un evento: chi, contro chi o che cosa, dove, la normale,
  la velocità relativa, l'energia. Va al danno (sezione 8), all'host (le
  risposte di CIGI), a Blueprint.
- **In Unreal** le parti hanno anche una collisione "solo interrogazioni":
  così le tracce di Unreal (il mouse che sceglie un'entità, i sensori che
  guardano) le colpiscono. Nessuna fisica di Unreal sulle entità remote.

---

## 8. Danno (M6)

Il danno ha due ingressi e tre uscite.

**Ingressi.** Il **protocollo** (DIS: i bit di aspetto dell'Entity State —
nessuno, leggero, medio, distrutto; fumo, fiamme —; CIGI: i comandi di
componente dell'host) e gli **eventi nostri** (una collisione, un impatto: il
danno di una parte cresce con l'energia oltre una soglia).

**Lo stato.** Per entità un livello (intatto, leggero, medio, distrutto) e per
parte una "salute" da 1 a 0. Si sale solo: un'entità non si ripara da sola.

**Uscite.**

1. **Come si vede**: lo switch del danno del modello se c'è (molti modelli
   OpenFlight hanno uno switch "damage" con le versioni intatta e distrutta),
   o un modello alternativo dalla tabella; altrimenti il materiale si annerisce
   (bruciato) a chiazze. Fumo e fiamme: particelle come la pioggia (una mesh
   aperta dal materiale), legate a un punto del modello.
2. **Cosa si stacca**: le parti oltre la soglia diventano detriti, entità
   locali con una balistica semplice.
3. **Il calore**: un incendio è una sorgente di calore enorme per l'IR
   (sezione 9). Un mezzo bruciato resta caldo a lungo.

E le articolazioni di una parte distrutta si bloccano.

---

## 9. La simulazione termica (M4)

**A cosa serve.** Un sensore IR non vede il colore: vede la **radianza**
emessa, cioè la temperatura e l'emissività di ogni superficie, attenuata
dall'aria. Per disegnare l'immagine IR di un carro serve sapere quanto è caldo
il motore, la marmitta, i cingoli, la corazza al sole e quella all'ombra.

**Il modello: nodi termici concentrati.** Ogni entità ha poche **zone**
(scafo, motore, scarico, pneumatici o cingoli, freni, abitacolo, canna, ugello
e pennacchio per i missili). Ogni zona è un nodo con:

- una **capacità termica** `C` (J/K): quanto ci mette a scaldarsi;
- un'**area** esposta, un'**emissività** ε e un **assorbimento solare** α
  (vernice chiara o scura);
- una **potenza interna** `P` (W): il motore acceso al regime dato, lo
  sparo, le frecce dei freni, il fuoco;
- **conduttanze** verso le altre zone (il motore scalda lo scafo).

L'equazione di ogni nodo:

```
C dT/dt = P                                  potenza interna
        + α A E_sole cos(angolo)             il sole (dal cielo: direzione e luce)
        + ε σ A (F_cielo T_cielo⁴ + F_suolo T_suolo⁴ − T⁴)   irraggiamento
        + h A (T_aria − T)                    convezione (h cresce con la velocità
                                              dell'aria: vento + moto dell'entità)
        + Σ G_ij (T_j − T)                    conduzione fra zone
```

Si integra con Eulero implicito (stabile anche con passi lunghi e zone
leggere), a pochi hertz: la temperatura cambia in minuti, non in frame.

**Gli ingressi ci sono quasi tutti.** La temperatura dell'aria alla quota
dell'entità e il vento: dal meteo (`UGeoWeatherSubsystem`). Il sole (direzione
e luce) e la notte: dal cielo (`UGeoSkySubsystem`). Le nuvole (che cambiano la
temperatura apparente del cielo: un cielo sereno di notte "è" a −40 °C, uno
coperto è quasi all'aria): dal meteo. Il moto: dallo stato canonico. Lo stato
del motore: dal protocollo (DIS: il bit "motore acceso"; CIGI: i componenti) o
dalla velocità.

**Gli effetti che il modello deve dare, e che i test controlleranno:**

- di giorno al sole una vernice scura è più calda di una chiara, e un mezzo
  fermo è più caldo dell'aria;
- di notte con il cielo sereno un mezzo spento diventa **più freddo dell'aria**
  (irraggia verso il cielo freddo): il classico "contrasto invertito" dell'IR;
- un motore acceso si scalda in minuti e si raffredda in decine di minuti;
- il vento e la velocità raffreddano (convezione forzata);
- un pennacchio di missile è a centinaia di gradi; un incendio di più.

**Le proprietà** vengono da un descrittore per modello (le zone, quali parti e
materiali ne fanno parte, i numeri). Senza descrittore, valori di default per
dominio (un'auto, un carro, un aereo, una nave). OpenFlight ha già, per ogni
faccia, un **codice di materiale IR** e un **codice di superficie** (SMC): il
lettore li conserva (M1), e una tabella li traduce in zone e materiali.

**L'uscita** è, per ogni zona, una temperatura (K) e un'emissività: vanno al
materiale delle parti (Custom Primitive Data) e a un'interfaccia per i
sensori. Il sensore (dopo) convertirà la temperatura in radianza nella banda
(Planck integrato su 3–5 µm o 8–12 µm), aggiungerà l'atmosfera (la
visibilità del meteo), il guadagno automatico e il rumore. Anche il **fondo**
(terreno, acqua, edifici, alberi) avrà la sua temperatura: le classi di
copertura del suolo ci sono già (ESA WorldCover), e sarà un capitolo dei
sensori.

---

## 10. Altro da mettere in scaletta

Cose che non sono state chieste ma che un IG con entità vere si troverà a
dover avere. In ordine di quanto si faranno sentire:

1. **Visibilità da lontano.** Un aereo a 20 km è più piccolo di un pixel e
   sparisce; un IG lo disegna almeno come un punto (come i lampioni e le
   stelle: una dimensione minima in pixel), e per le grandi distanze usa
   versioni semplificate (i LOD del modello, poi impostori).
2. **Le luci delle entità**: luci di navigazione (rossa a sinistra, verde a
   destra, bianca in coda), anticollisione lampeggianti, fari di atterraggio,
   fari delle auto di notte. OpenFlight ha i **punti luce** nel modello: il
   lettore li conserva già (M1). Con il cielo di notte e i lampioni, senza
   luci le entità di notte sono invisibili.
3. **Assetto sul terreno e sull'acqua.** Un'auto appoggiata segue la quota ma
   non la pendenza; con tre o quattro punti di contatto segue anche il pendio.
   Una nave sulle onde (lo spettro delle onde c'è già): beccheggio, rollio e
   sussulto dai punti dello scafo; e la **scia**.
4. **Effetti**: fumo dello scarico, polvere sugli sterrati e sotto i rotori, la
   scia di condensazione degli aerei in quota (il criterio di Appleman: con la
   temperatura del meteo si sa dove si formano), vampa e scia dei missili,
   esplosioni, crateri (il terreno ha già un aggancio per modificare le quote).
5. **Interrogazioni dell'IG**: quota sotto un punto (HAT/HOT), linea di vista,
   intersezioni — servono a CIGI, alle collisioni e ai sensori.
6. **Il meteo sulle entità**: bagnate sotto la pioggia, la neve sulle
   superfici orizzontali, il ghiaccio (i parametri del meteo ci sono già).
7. **Registrazione e riproduzione** del flusso delle entità: per rivedere un
   esercizio, per riprodurre un problema.
8. **Selezione e ispezione**: clic su un'entità, un riquadro con lo stato, le
   parti, le temperature, il danno.
9. **Suoni**: motori con l'effetto Doppler (il tuono ha già la sua sintesi).
10. **Sensori** (la fase dopo): IR (questa sezione 9), intensificatori di luce
    (NVG: il cielo di notte, la luna, le stelle, i lampioni ci sono già), TV,
    radar (la sezione equivalente radar, dalla forma e dai materiali).

---

## 11. La scaletta

Ogni pezzo si verifica prima del successivo; l'ordine si può cambiare. Da M1
a M7 sono fatti: le sezioni dalla 12 alla 18 dicono cosa c'è.

| | Pezzo | Si verifica con |
|---|---|---|
| **M1** | **Lettura dei modelli**: dati del modello, OpenFlight (gerarchia, DOF, switch, LOD, sequenze, riferimenti esterni, istanze, palette di texture/materiali/colori, mesh, codici IR), OBJ+MTL, texture SGI; il rig; le regole `file` nella tabella dei modelli con `scale`/`yaw`/`up`/`forward`/`offset`; in Unreal la cartella esterna, il caricamento su un thread, mesh e texture condivise, le parti con i DOF, gli switch e i LOD; `geo.Entities.ModelFolder`, `geo.Entities.ModelInfo`, `geo.Entities.Dof`, `geo.Entities.Switch`; uno strumento da riga di comando (`geomodel_info`) per guardare dentro i propri `.flt` senza Unreal | test (file costruiti byte per byte dalla specifica: un cubo, unità in piedi, un DOF, switch, LOD, riferimento esterno, mesh a strisce), `geomodel_info` sui modelli veri, e in Unreal i modelli del database |
| **M2** | **glTF 2.0** (testo e binario, materiali PBR, gerarchia, animazioni) e **conversione** dei formati chiusi: `geoworld convert-models` con `osgconv` (`.ive`, `.osgb`...) e FBX2glTF/Blender (`.fbx`, `.3ds`, `.dae`...) | test su glTF costruiti a mano; conversione di un `.ive` e di un `.fbx` veri |
| **M3** | **Articolazioni e animazione**: lo stato del modello per entità, la tabella delle articolazioni (DIS, CIGI, nomi), curve, regole procedurali (rotori, ruote, eliche), animazioni di glTF, sequenze di OpenFlight, cavi a catenaria, punti di attacco e carichi che si staccano | test (interpolazioni, limiti, catenaria) e in Unreal un carro con la torretta, un elicottero con il rotore |
| **M4** | **Termica**: zone, descrittore, solutore implicito, accoppiamento con meteo, cielo e moto; temperatura per parte verso il materiale; codici IR di OpenFlight | test fisici (stato stazionario, costanti di tempo, sole e vernice, notte serena, vento) e una vista "falsi colori" in Unreal |
| **M5** | **Collisioni e interrogazioni**: forme per parte, griglia, test esatti, terreno, eventi; HAT/HOT, linea di vista; collisione "solo interrogazioni" in Unreal | test geometrici; due entità del generatore che si scontrano |
| **M6** | **Danno**: livelli, salute per parte, switch/modello/materiale bruciato, fumo e fuoco, detriti, calore | test; il generatore che "colpisce" un'entità |
| **M7** | **Luci e visibilità** (luci di navigazione e punti luce di OpenFlight, dimensione minima in pixel), **assetto** su terreno e onde, **effetti** (scarico, polvere, scie, contrail) | in Unreal, di notte e di giorno |

Poi CIGI e DIS (la Fase 7 continua: le loro articolazioni, i comandi di
componente, le richieste di collisione e di quota usano M3, M5, M6), e i
sensori, che useranno M4.

---

## 12. Il primo pezzo (M1): cosa c'è, e cosa si è deciso scrivendolo

### 12.1 Dove sta

| | |
|---|---|
| `GeoEntities/Public/Models/ModelData.h` | il modello fedele al file: `FAffine`, gli assi dei formati, materiali, texture, mesh, nodi (gruppo, oggetto, DOF, LOD, switch, sequenza, riferimento esterno), punti luce; `AddPolygon` (normale di Newell, ventaglio) |
| `.../Models/ModelFiles.h` | i percorsi (`\` e `/`, maiuscole) e **dove si cerca una texture** (`ResolveReferencedFile`) |
| `.../Models/SgiImage.h` | le immagini SGI (`.rgb`, `.rgba`, `.int`, `.inta`, `.sgi`, `.bw`) di OpenFlight, grezze e RLE |
| `.../Models/ObjReader.h` | OBJ + MTL |
| `.../Models/OpenFlightReader.h` | OpenFlight (15.x e 16.x): record, palette, gerarchia, DOF, LOD, switch, sequenze, istanze, riferimenti esterni, mesh, punti luce |
| `.../Models/ModelRig.h` | **il rig**: assi dell'attore, metri, parti, condizioni di visibilità, il movimento dei DOF |
| `.../Models/ModelLoader.h` | quale lettore per quale estensione, e cosa dire per i formati da convertire |
| `.../Entities/EntityModels.h` | le regole `file` della tabella dei modelli, con `scale`, `yaw`, `offset`, `up`, `forward` |
| `GeoEntities/Private/ModelLibrary/GeoModelLibrary.{h,cpp}` | la libreria: un thread di lavoro per leggere, il game thread per mesh, texture e materiali |
| `GeoEntities/Public/GeoEntitySubsystem.h` | gli attori con le parti, `geo.Entities.Dof`, `geo.Entities.Switch`, LOD dalla camera |
| `GeoWorldEditor/Private/GeoTerrainMaterialFactory.cpp` | `M_GeoEntity`, `M_GeoEntityMasked`, `M_GeoEntityTranslucent` (`geo.Imagery.CreateMaterial`) |
| `Tools/StandaloneTests/geomodels_main.cpp` | 48 test, con un OpenFlight scritto byte per byte |
| `Tools/StandaloneTests/geomodel_info.cpp` | `geomodel_info <modello> [cartella]`: dentro un modello senza Unreal |

Lo strato puro (`Models/`) è header-only e senza Unreal; i controlli statici
lo sanno. La cartella privata si chiama `ModelLibrary`, non `Models`: un nome
uguale a una cartella pura farebbe pensare ai controlli che sia pura.

### 12.2 Decisioni prese scrivendo

**Un punto solo di conversione.** I lettori riempiono `FModel` nelle
convenzioni del formato e in metri (le unità di OpenFlight si convertono
subito, sono un fatto del file); `BuildRig` porta tutto negli assi
dell'attore, gira i triangoli, gira le V delle UV. Il test di ogni formato
guarda **nell'attore**: l'alto del file è +Z, l'avanti è +X, i triangoli
guardano fuori (calcolato con le coordinate, non con le normali, che
potrebbero sbagliare nello stesso modo).

**Le correzioni della regola si applicano dopo gli assi**: prima il formato
diventa attore, poi `scale`, `yaw` (positiva a destra, come la bussola: è il
verso degli utenti, non quello di OpenFlight), `offset`. `up` e `forward`
sostituiscono gli assi del formato quando il modello non li rispetta.

**Le parti nascono solo dove servono** (sezione 5). Il carro dei test, fatto di
gruppi, oggetti, matrici, una torretta, uno switch del danno, un LOD e una
sequenza, diventa 8 parti: la radice e solo i nodi che si muovono o si
spengono. Le parti
vuote (un DOF senza geometria sotto e senza figli) si tolgono.

**Il DOF è `Prima · Moto · Dopo`**, con Prima = (trasformazioni sopra) ·
Frame e Dopo = Frame⁻¹ · (trasformazioni sopra)⁻¹: il moto avviene negli assi
del DOF (origine, asse x, piano xy del record), ma la parte resta nel
sistema della madre. Il moto è T · Rz(imbardata) · Rx(beccheggio) ·
Ry(rollio) · S, con i limiti del file (`ClampDof`). I valori sono **quelli di
OpenFlight**: imbardata positiva a **sinistra**. Il test lo fissa con una
canna che, a +90, va a sinistra.

**Le texture nominate con il percorso di un'altra macchina** sono la regola,
non l'eccezione (`D:\Progetti\db\tex\carro.rgb`). L'ordine: com'è
scritto; relativo al modello; il nome accanto al modello; nelle cartelle
`textures`, `Textures`, `tex`; nella cartella sopra; **per nome** in tutta la
cartella dei modelli (un indice fatto una volta, sul thread di lavoro, al
primo modello). Le maiuscole non contano. Quelle che mancano si contano e si
dicono; la faccia resta del suo colore.

**Le SGI con il decodificatore nostro**, le altre (PNG, JPEG, BMP, TGA,
TIFF...) con l'`ImageWrapper` di Unreal, tutte in BGRA, con le
mipmap fatte da noi (`Tiles::BuildMipChain`, come l'ortofoto); oltre 4096
pixel di lato si parte dalla prima mip che ci sta. Le texture si ripetono
(wrap) in U e V: i modelli le usano così.

**Tre materiali, non uno**: opaco (a una faccia), **tagliato** (a due facce,
con la maschera dall'alfa: alberi, reti, cavi), **trasparente** (vetri). La
scelta è per materiale del file (`MaterialMode`): trasparente se il
materiale lo dice, tagliato se è a due facce o la texture ha l'alfa, opaco
altrimenti. Il colore è il colore del vertice (OpenFlight lo mette sulla
faccia) per la texture per una tinta; i colori dei vertici sono sRGB, si
elevano al quadrato nel materiale per tornare lineari. Se i materiali non ci
sono, il materiale di base del motore e una frase rossa che dice cosa
lanciare.

**Il lavoro diviso in due**: sul thread di lavoro (UE::Tasks) il file, i
riferimenti esterni, il rig, le texture decodificate e le loro mip; sul game
thread **un modello per frame**: le `UTexture2D`, le istanze dei materiali, una
`UStaticMesh` per parte con `BuildFromMeshDescriptions` e `bFastBuild` (come
gli alberi, funziona anche nel gioco impacchettato). Il primo F-16 non deve
fermare il frame per leggere un file da 20 MB.

**Un modello si legge una volta**, con chiave = file + testo della regola:
lo stesso file con due correzioni sono due rig. Mesh, texture e materiali
sono condivisi fra tutte le entità con quella regola; ogni entità ha il suo
**stato del rig** (valori dei DOF, maschere degli switch).

**Mentre il modello arriva**, l'entità ha le scatole del suo dominio; quando
è pronto l'attore si rifà, al quarto di secondo dopo. Un modello che non si
legge lascia le scatole in **magenta** e il nome dice "(modello non letto)";
`geo.Entities.Models` dice perché.

**L'attore**: la radice (la posizione e l'assetto della Fase 7), sotto un
componente "Modello" scalato di 100 (il rig è in metri, Unreal in
centimetri), sotto le parti in metri. Senza collisioni (M5).

**I LOD** si scelgono con la distanza della camera **dal centro del LOD**
(nel sistema del modello), quattro volte al secondo, insieme alla scelta
degli attori. Gli **switch** partono dalla maschera del file. Le
**sequenze** mostrano il fotogramma 0: farle girare è M3.

**OpenFlight, i dettagli che contano** (tutti con un test): i bit dei flag si
contano dal più significativo; i record di continuazione si attaccano al
precedente; il record di matrice è a vettore riga (la traslazione nell'ultima
riga); la mesh è la faccia spostata di 4 byte; le istanze si clonano dove
sono usate; i riferimenti esterni si leggono ricorsivamente (fino a 8 livelli)
e si attaccano sotto il loro nodo; un record sconosciuto seguito da un Push
diventa un gruppo, così i figli non si perdono; le facce **nascoste** e i
**punti luce** non sono geometria (i punti luce restano da parte per M7); il
codice IR di faccia e materiale resta da parte per M4.

**FBX e IVE non si leggono, si dice come convertirli.** FBX è chiuso (l'SDK di
Autodesk non è ridistribuibile in un plugin); IVE è il formato binario
interno di OpenSceneGraph, cambia con la versione. Il messaggio dice il
comando: `osgconv modello.ive modello.flt`, o FBX2glTF / Blender verso glTF
(M2) o OBJ. Nell'editor, un FBX si importa come asset e la regola usa
`asset`.

**Gli strumenti**: `geo.Entities.ModelInfo` in Unreal e `geomodel_info` da riga
di comando dicono le stesse cose (formato, misure, parti, DOF con i limiti,
switch, texture trovate e no, avvisi): il primo controllo da fare su un
modello nuovo, prima di metterlo in una regola.

### 12.3 Cosa non è provato

Tutto il codice Unreal (non si compila qui) e i `.flt` **veri**: i test usano
file scritti byte per byte dalla specifica 16.4. Un database reale avrà
record e varianti che la specifica descrive male o che i modellatori usano a
modo loro: `geomodel_info` è fatto per trovarli.

### 12.4 Il prossimo pezzo

M2: glTF 2.0 (`.gltf` e `.glb`, gerarchia, materiali PBR, animazioni) e
`geoworld convert-models`, che converte una cartella di `.ive`/`.osgb`/`.fbx`
con `osgconv` e FBX2glTF se ci sono.

---

## 13. Il secondo pezzo (M2): glTF, le animazioni dei file, la conversione

### 13.1 Dove sta

| | |
|---|---|
| `GeoEntities/Public/Models/Json.h` | un lettore JSON piccolo (RFC 8259), puro: numeri letti a mano, profondità limitata, errori con riga e colonna |
| `.../Models/GltfReader.h` | glTF 2.0: `.gltf` (con `.bin` accanto o `data:` in base64) e `.glb`; accessor (anche interi normalizzati e `sparse`), triangoli, strisce, ventagli; materiali PBR; texture in file, in `data:` o dentro il `.glb`; nodi con matrice o traslazione/rotazione/scala; scheletri nella posa di riposo; luci (`KHR_lights_punctual`); animazioni |
| `.../Models/ModelData.h` | in più: `FTrs` (la posa di glTF), i quaternioni (matrice, slerp, dalla matrice), le curve (`FAnimCurve`, `SampleCurve`: gradino, lineare, cubica di Hermite), le animazioni del modello, le texture incorporate, `EAlphaMode`, metallo e rugosità |
| `.../Models/ModelRig.h` | in più: le parti **animate** (`EPartKind::Animated`), le animazioni del rig, `ApplyAnimation`, `PartToRoot`, le pose nello stato del rig |
| `.../Entities/EntityModels.h` | in più: `anim <nome|numero>` nelle regole `file` |
| `GeoEntities/Private/ModelLibrary/GeoModelLibrary.cpp` | le texture incorporate; il materiale secondo il modo dell'alfa di glTF; metallo, rugosità, soglia del ritaglio |
| `GeoEntities/Public/GeoEntitySubsystem.h` | le animazioni per entità, a ogni frame; `geo.Entities.Animation` |
| `GeoWorldEditor/Private/GeoTerrainMaterialFactory.cpp` | `M_GeoEntity*` con i parametri `Metallic`, `Roughness`, `AlphaCutoff`, `IgnoreAlpha` |
| `Pipeline/geoworld/modelconvert.py` | `geoworld convert-models`: `osgconv`, FBX2glTF, Blender |
| `Tools/StandaloneTests/geogltf_main.cpp` | 50 test: JSON, quaternioni e curve, quattro glTF costruiti byte per byte, i file sbagliati, la tabella, e un `.glb` scritto da Blender |
| `Tools/StandaloneTests/make_blender_tank.py`, `Source/GeoTiles/TestData/blender_tank.glb` | il carro di Blender (scafo, torretta animata, canna): un esportatore vero nei test |
| `Pipeline/tests/test_modelconvert.py` | 11 test con strumenti finti |

### 13.2 Decisioni prese scrivendo

**Un JSON nostro, non quello di Unreal.** Lo strato puro gira senza Unreal (i
test, `geomodel_info`) e non vuole librerie esterne. Sono 300 righe: oggetti,
array, stringhe con gli escape (anche le coppie surrogate verso UTF-8),
numeri. I numeri si leggono **a mano** e non con `strtod`, che dipende dal
*locale*: con quello italiano "0.5" si legge 0. L'accesso è tollerante
(`V["a"][3]` su quello che non c'è dà null): i default li decide glTF.

**Le convenzioni di glTF nel punto solito.** +Y in alto, +Z avanti, −X a
destra, metri, destrorso: `FAxisConvention::Gltf()` c'era già, e `BuildRig`
gira i triangoli come per gli altri formati. Le UV di glTF hanno l'origine in
alto come Unreal: **non** si girano (`bUvOriginBottom = false`), e un test lo
fissa.

**I colori lineari.** glTF scrive colori dei vertici e fattori in lineare; i
vertici del rig sono "sRGB" e il materiale li eleva al quadrato. Si scrive la
**radice quadrata**: andata e ritorno esatti con l'approssimazione del
materiale (0,25 lineare diventa 128, e torna 0,25). Il fattore del colore di
base finisce nei vertici, come il `Kd` di OBJ.

**I default di glTF.** Senza `pbrMetallicRoughness`, metallo **1** e
rugosità 1 (la specifica dice così, anche se sembra strano): si rispetta. Un
modello che ne esce troppo scuro e metallico è scritto così.

**L'alfa decide il materiale.** `OPAQUE` ignora l'alfa della texture,
`MASK` ritaglia sotto `alphaCutoff`, `BLEND` è trasparente. Il ritaglio dei
materiali di Unreal è una proprietà fissa (0,5), non un parametro: la soglia
del file si ottiene **spostando l'alfa** (alfa + 0,5 − soglia). Un materiale
`OPAQUE` a due facce usa il materiale tagliato (l'unico a due facce) con
`IgnoreAlpha = 1`. I formati vecchi (`EAlphaMode::Auto`) fanno come prima:
decide la texture.

**Metallo e rugosità** diventano parametri dei tre materiali (default 0 e
0,6: i modelli OpenFlight e OBJ restano come erano). Le texture normali, di
occlusione e metallo/rugosità **non** si usano ancora: servono le tangenti e
un materiale più grande, e per un IG visto da centinaia di metri valgono
poco. I fattori sì.

**Le texture dentro il file.** Nel `.glb` le immagini sono fette del buffer;
nei `.gltf` possono essere `data:`. `FModelTexture` porta i byte
(`Embedded`) e il tipo; la libreria li decodifica con l'`ImageWrapper` e poi
li **toglie** dal rig, che resta in memoria finché il modello serve.

**Un nodo animato diventa una parte**, come un DOF, e per la stessa ragione:
si muove. La sua trasformazione è `Prima · Posa(t) · Dopo`, con Prima = le
trasformazioni sopra di lui (cotte, nel sistema della madre) e Dopo = K⁻¹; la
posa (traslazione, quaternione, scala) resta **nelle coordinate del file**,
come i valori dei DOF di OpenFlight. Il resto della gerarchia continua a
cuocersi nei vertici. Un nodo animato senza niente sotto (un osso, un punto
vuoto) si toglie con il suo canale.

**Le curve** come le scrive glTF: a gradino, lineari (slerp per le rotazioni,
per la via più corta) e cubiche di Hermite (tangenti per secondo, moltiplicate
per la durata dell'intervallo). Prima della prima chiave vale la prima, dopo
l'ultima l'ultima: il giro (loop) lo decide chi chiama.

**Gli scheletri: la posa di riposo.** Una mesh con lo scheletro (persone,
animali) si deforma **una volta**, alla lettura, con le ossa nella loro posa
del file: `Σ peso · Globale(osso) · InversaDiBind(osso) · v`. Sta nella
radice, perché glTF ignora la trasformazione del nodo della mesh. Le
animazioni delle ossa non la muovono: far camminare le persone vuole una
`USkeletalMesh`, ed è un altro pezzo (non in scaletta finché non serve).

**I morph target** si ignorano, con un avviso. **Le estensioni**:
`KHR_mesh_quantization` (interi normalizzati: l'accessor li legge già),
`KHR_texture_transform` (applicata alle UV), `KHR_materials_emissive_strength`,
`KHR_materials_unlit` (il colore diventa luce propria), `KHR_lights_punctual`
(le luci diventano **punti luce**, come quelli di OpenFlight: per M7). Le
compressioni (Draco, meshopt) e le texture KTX2/WebP no: se il file le
**richiede**, l'errore dice come riesportarlo; `convert-models` con Blender
esporta senza.

**Le animazioni in Unreal.** Ogni entità ha la sua animazione che gira (da
quando, a che velocità, in loop o una volta) e la sua posa nello stato del
rig; a ogni frame, dopo la posizione dell'attore, la posa di adesso e le
trasformazioni delle parti animate. La regola `anim <nome>` fa girare
un'animazione per sempre (un radar, un rotore), con ogni entità in un punto
diverso del giro: cento radar uguali non girano in fase. Le animazioni dei
protocolli (DIS, CIGI) e le curve nostre sono M3: useranno la stessa posa.

**I formati chiusi si convertono**, con lo strumento giusto per ognuno:
`osgconv` per OpenSceneGraph verso `.flt` (l'unico formato aperto che
conserva DOF, switch e LOD), FBX2glTF per l'FBX se c'è, Blender per il resto
(e per l'FBX se FBX2glTF manca), in background con uno script nostro che
importa ed esporta in `.glb` con le animazioni e senza Draco. Come `make`: si
rifà solo quello che è cambiato. Dopo `osgconv` si leggono le texture che il
`.flt` nomina (i record 64) e si dice quali mancano.

**Un esportatore vero nei test.** I file costruiti a mano provano che il
lettore fa quello che pensiamo dica la specifica; non provano che la
pensiamo come Blender. Il carro di `make_blender_tank.py`, fatto con Blender
5.0.1 e passato dallo stesso script di `convert-models` (anche via FBX), è
nei test: misure, triangoli, e la torretta che con +90 gradi di Blender
porta la canna a **sinistra**.

### 13.3 Cosa non è provato

Il codice Unreal (non si compila qui). `osgconv` e FBX2glTF veri (i test
usano strumenti finti; Blender invece è stato provato davvero, come modulo
Python). I glTF di altri esportatori (3ds Max, Maya, Sketchfab): le varianti
ci saranno, e `geomodel_info` dice ora anche quanti triangoli sono girati
contro le loro normali.

### 13.4 Il prossimo pezzo

M3: le articolazioni. La tabella che lega i parametri articolati di DIS e
CIGI ai DOF e ai nodi dei modelli (con il segno degli angoli), le curve
nostre, le regole procedurali (rotori, ruote, eliche), le sequenze di
OpenFlight che girano, i cavi a catenaria, i carichi che si staccano.

---

## 14. Il terzo pezzo (M3): le articolazioni

### 14.1 Dove sta

| | |
|---|---|
| `GeoEntities/Public/Models/Articulation.h` | le convenzioni (`EMotion`, `FPartPose`, `ActorRotation`: imbardata a destra, beccheggio in su, rollio ala destra giù), da una posa ai valori di un DOF di OpenFlight (`PoseToDof`), il moto attorno a un perno (`PoseMotion`), le curve nostre (`FScalarCurve`: gradino, lineare, morbida), il fotogramma di una sequenza (`SequenceFrame`), la catenaria (`CatenaryPoints`, `CatenaryLengthFromSag`) |
| `.../Models/ModelDescriptor.h` | il **descrittore** del modello (`<nome>.geoworld.json`): articolazioni, regole procedurali, curve, sequenze, punti di attacco, cavi; il lettore (`ParseModelDescriptor`), quello automatico dai nomi delle parti (`AutoDescriptor`), i parametri articolati di DIS (`DisMetricToMotion`) |
| `.../Models/RigDrive.h` | chi muove le parti: `BindDescriptor` (i nomi diventano indici, i punti diventano punti delle parti), `DriveRig` (a ogni frame: protocolli, comandi, pose a mano, regole, curve, sequenze), `AttachPointToRoot`, `CableToRoot` |
| `.../Models/ModelRig.h` | in più: le parti **tenute** perché il descrittore le nomina (`KeepNodes`, `bArticulated`, `Pivot`), il moto in più di ogni parte (`FRigState::Extra`), i tempi delle sequenze |
| `.../Entities/EntityRegistry.h` | in più: le articolazioni dei protocolli per entità (a pezzi o complete), i carichi sulle stazioni, l'aspetto (danno, motore acceso, luci), l'aggancio a un'entità madre (CIGI) |
| `.../Entities/EntityModels.h` | in più: `desc <file>` nelle regole `file` |
| `GeoEntities/Private/ModelLibrary/GeoModelLibrary.cpp` | il descrittore si legge (o si fa automatico) e si aggancia al rig sul thread di lavoro, prima di condividerlo |
| `GeoEntities/Public/GeoEntitySubsystem.h` | lo stato di guida per entità, i cavi, i carichi; `geo.Entities.Articulate`, `geo.Entities.Curve`, `geo.Entities.Store`; il descrittore in `geo.Entities.Dof` e `geo.Entities.ModelInfo` |
| `Source/GeoTiles/TestData/blender_tank.geoworld.json` | il descrittore d'esempio del carro di Blender: torretta e canna per DIS e CIGI, il rinculo, una stazione, il cavo dell'antenna |
| `Tools/StandaloneTests/geoarticulation_main.cpp` | 44 test: convenzioni, DOF e parti tenute, velocità integrate, regole, curve, sequenze, catenaria, attacchi e cavi, descrittore (letto, sbagliato, automatico), registro, e il descrittore d'esempio sul `.glb` vero |
| `Tools/StandaloneTests/geomodel_info.cpp` | in più: il descrittore (che cosa risponde a DIS e CIGI, le parti che mancano) e il contenitore di ogni parte nelle coordinate della radice |

### 14.2 Decisioni prese scrivendo

**Un descrittore per modello, accanto al modello.** Quello che il file non
dice (che la "torretta" è il parametro 4096 di DIS, che il rotore fa 280
giri, dove stanno le stazioni) sta in un JSON con lo stesso nome:
`carro.flt` → `carro.geoworld.json`. Segue il modello quando lo si copia, e
vale anche dopo una conversione (`carro.ive` → `carro.flt`). Una regola della
tabella può nominarne un altro (`desc altro.geoworld.json`): lo stesso modello
con due configurazioni. Le sezioni dei pezzi dopo (`thermal`, `collision`,
`damage`, `lights`, `effects`) stanno nello stesso file; oggi si tengono e
non si protesta.

**Le coordinate del descrittore sono quelle del rig**: assi dell'attore
(avanti, destra, alto), metri, dopo le correzioni della regola (scala,
`yaw`, `up`). Sono quelle che `geomodel_info` stampa per ogni parte ("nella
radice: avanti 1.00..5.00 ..."): chi scrive un perno o una stazione le legge
lì, senza aprire il modellatore. `BindDescriptor` le porta nel sistema della
parte, così un punto segue la sua parte quando si muove.

**Gli angoli nella convenzione di DIS**, per tutto quello che arriva da fuori
e dai comandi: imbardata positiva a destra, beccheggio in su, rollio ala
destra giù (`ActorRotation`). OpenFlight gira l'imbardata al contrario (la
regola della mano destra su Z in alto): `PoseToDof` cambia il segno, e solo
lì. `geo.Entities.Dof` resta nei gradi di OpenFlight (muove il DOF del file,
come prima); `geo.Entities.Articulate` parla DIS.

**Tutto si somma sulla posa della parte.** Una parte può essere mossa da un
protocollo, da un comando, da una regola, da una curva: le cause si sommano
(un rotore che gira e un comando che lo inclina). I comandi **sostituiscono**
il protocollo sulla stessa voce (stessa sorgente, stesso numero, stesso
asse): per provare la torretta a mano mentre DIS manda la sua. Poi una parte
che è un DOF riceve la posa come valori del DOF, **dentro i suoi limiti**; le
altre come moto attorno al perno.

**Le parti che non sono DOF.** Un glTF o un OBJ non hanno DOF: la torretta è
un nodo come gli altri e il rig lo cuocerebbe nei vertici della madre. Il
descrittore la **nomina**, e il rig la tiene come parte (`KeepNodes`), con un
perno: di default il centro della sua geometria, che per una torretta va
bene e per una canna no (la canna si alza attorno agli orecchioni, dietro):
il perno si scrive nel descrittore. Il moto agisce **dentro** la parte, prima
della sua trasformazione: si somma all'animazione del file, se c'è.

**I parametri articolati di DIS: classe più metrica.** Il tipo di un
parametro è un multiplo di 32 (la parte: 4096 torretta, 4416 cannone) più la
metrica (11 azimut, 13 elevazione, 15 rotazione, 5/7/9 x/y/z, 1 posizione, 3
estensione); il numero pari dopo è la sua velocità, che si **integra** nel
tempo. Nel descrittore si scrive la classe (e ogni asse che arriva va alla
parte) o il tipo completo (un asse solo). CIGI manda sei valori per parte
(Articulated Part Control: imbardata, beccheggio, rollio, x, y, z), con il
suo numero di parte.

**Le regole procedurali.** I rotori inseguono i giri voluti con una costante
di tempo di 3 s: partono e si fermano piano, non scattano quando il motore
si accende (`when: engine` guarda l'aspetto dell'entità). Le ruote girano di
`velocità / raggio` lungo l'avanti del corpo (in retromarcia al contrario).
Lo sterzo è quello di una bicicletta equivalente:
`tan(angolo) = passo × velocità d'imbardata / velocità`, con la velocità
d'imbardata dalla traccia dell'entità.

**Le curve nostre** (il carrello, un portellone, il rinculo) hanno chiavi
(tempo, valore) a gradino, lineari o morbide (smoothstep fra le chiavi: parte
e arriva piano); partono con un comando (o, poi, con un evento), anche
all'indietro, e finita la curva restano all'ultimo valore.

**Le sequenze di OpenFlight girano** con il tempo del file (durata del giro,
dell'ultimo fotogramma, numero di giri, avanti e indietro); il descrittore le
può rallentare, fermare, spegnere. La visibilità dei fotogrammi si decide con
la camera dell'ultima scelta degli attori (al più un quarto di secondo fa).

**Il descrittore automatico** quando non ce n'è uno: dai nomi dei nodi
("rotor"/"rotore", "prop"/"elica", "wheel"/"ruota", "turret"/"torretta",
"gun"/"cannon"/"barrel"/"canna"). È un aiuto per vedere subito qualcosa che
si muove, non una garanzia: `geo.Entities.Dof` e `geomodel_info` dicono
"automatico".

**I cavi.** Una catenaria fra due punti di due parti (anche dello stesso
modello: l'antenna dalla torretta allo scafo), con la lunghezza o la freccia;
si ridisegna a ogni frame se una parte si muove. In Unreal è una fila di
cilindri del motore (i segmenti del descrittore), del colore del descrittore.
I cavi fra **due entità** (il traino, le linee elettriche fra piloni di
modelli diversi) usano la stessa funzione: vengono con gli effetti (M7).

**I carichi sulle stazioni.** DIS dice che cosa porta ogni stazione (i
parametri "attached part": stazione e tipo di entità); il descrittore dice
dove sta la stazione (`attach_points`). Il carico prende il modello dalla
tabella **come un'entità** (un missile ha la sua regola), a riposo, e segue il
punto di attacco (un pilone su un'ala che si piega). Quando DIS lo toglie
dall'elenco e crea l'entità munizione, il carico sparisce dalla stazione e
l'entità vola per conto suo: lo **stacco** lo fa il protocollo.
`geo.Entities.Store` mette, toglie, vuota a mano.

### 14.3 Cosa non è provato

Il codice Unreal (non si compila qui): la guida delle parti a ogni frame, i
cilindri dei cavi, i carichi. Lo strato puro sì: 44 test, anche sul carro
esportato da Blender con il suo descrittore (torretta a 90 gradi, canna
alzata attorno agli orecchioni, il suo limite, la stazione e il cavo che
girano con la torretta, il rinculo). Non c'è ancora lo stacco **locale** di un
carico (un missile che simuliamo noi, senza un protocollo che lo crei): viene
con gli eventi (M6) e con CIGI.

### 14.4 Il prossimo pezzo

M4: la termica. Le zone del descrittore (`thermal`), il solutore implicito,
il meteo, il cielo e il moto dell'entità; la temperatura per parte verso il
materiale, e i falsi colori.

---

## 15. Il quarto pezzo (M4): la termica

### 15.1 Dove sta

| | |
|---|---|
| `GeoEntities/Public/Models/Thermal.h` | le zone (`FThermalZone`, `FThermalModel`), il mondo (`SolarFlux`, `SkyTemperatureK`, `GroundTemperatureK`, `ConvectionCoefficient`, `RecoveryTemperatureK`), il passo implicito (`StepThermal`), lo stato stazionario (`SoakThermal`), il cambio di modello (`RemapThermal`), le zone di serie (`DefaultThermalModel`), la sezione `thermal` del descrittore (`ParseThermalSection`), le parti da tenere e la zona di ogni parte (`ThermalKeepNodes`, `PartZones`), i falsi colori (`ThermalColour`) |
| `GeoEntities/Private/ModelLibrary/GeoModelLibrary.cpp` | la sezione `thermal` si legge con il descrittore; il rig tiene le parti delle zone (anche quelle di serie: motore, scarico, ruote, ugello, fumaiolo) |
| `GeoEntities/Public/GeoEntitySubsystem.h` | la termica di ogni entità del registro (anche senza attore), un passo al secondo; il meteo e il cielo come ingressi; i falsi colori; `geo.Entities.Thermal`, `geo.Entities.ThermalView`, `geo.Entities.ThermalSpeed`, `geo.Entities.Engine`; `GetEntityThermal` per i sensori |
| `Source/GeoTiles/TestData/blender_tank.geoworld.json` | in più: le zone del carro (scafo, canna, motore, scarico) |
| `Tools/StandaloneTests/geothermal_main.cpp` | 45 test: le formule del mondo, il passo implicito (stazionario, stabilità, convergenza, bilancio), gli effetti (vernice scura e chiara, notte serena, motore e termostato, vento, ruote, pennacchio, persona, nave, aereo veloce), il descrittore, le zone delle parti, i falsi colori |

### 15.2 Decisioni prese scrivendo

**Nodi concentrati, poche zone.** Un sensore IR non risolve i millimetri: per
un carro a un chilometro bastano lo scafo, il motore, lo scarico, le ruote, la
canna. Ogni zona ha una temperatura sola e l'equazione della sezione 9; le
zone si scambiano calore per conduzione (`links`, in W/K). Gli elementi
finiti sarebbero un altro mestiere, e per un IG non cambiano l'immagine.

**Eulero implicito, e il passo infinito.** L'equazione è rigida (lo scarico
leggero e lo scafo pesante hanno costanti di tempo da secondi a ore): un
metodo esplicito vorrebbe il passo della zona più veloce. Quello implicito è
stabile con qualsiasi passo: si fa un passo al secondo (anche 3600 con il
tempo accelerato) e un passo **infinito** dà direttamente lo stato
stazionario. Il termine T⁴ si linearizza attorno alla stima e si itera
(Newton: due o tre giri, venti per lo stazionario). Il sistema (una riga per
zona) si risolve con Gauss: poche zone, denso va benissimo.

**Due vincoli.** Una zona **fissa** (`fixed_c`) quando è attiva sta a quella
temperatura: il pennacchio di un missile, l'ugello di un getto, una persona.
Un **termostato** (`max_c`): il motore non supera i 90 gradi perché il
radiatore porta via il resto; se la soluzione lo supera, la zona si fissa al
massimo e si risolve di nuovo (poche volte: una per zona al più).

**Il mondo, con formule note.** Il sole: la massa d'aria di Kasten e Young e
l'attenuazione di Meinel; le nuvole tolgono il diretto in proporzione alla
copertura e lasciano un diffuso che, coperto, è il 28% del sereno. Il cielo:
la temperatura di Swinbank (sereno: a 15 gradi d'aria il cielo "è" a −3; è la
temperatura di tutto lo spettro: quella nella finestra 8–12 µm, più fredda, è
dei sensori). La convezione: McAdams (5,7 + 3,8 v) fino a 5 m/s, poi come
v^0,8. L'aria che si ferma sulla superficie di un aereo veloce si scalda:
la **temperatura di recupero**, T + 0,85 v²/(2 cp), +38 gradi a 300 m/s. Il
suolo che le facce di lato vedono: l'aria più 12 gradi a 1000 W/m², meno 3
di notte con il sereno (il fondo vero è dei sensori).

**Le zone di serie.** Senza descrittore, per tipo e dominio di DIS: un
veicolo terrestre (scafo, motore con il termostato a 90, scarico, ruote che si
scaldano andando), un aereo (fusoliera, motore a 300 al più, ugello a 500),
una nave (scafo nell'acqua per un terzo, fumaiolo), un sottomarino, una
munizione (corpo, pennacchio a 1500), una persona (30 gradi). I numeri sono
per una grandezza di riferimento e scalano con quella del modello (aree con
il quadrato, capacità con il cubo): ordini di grandezza, non un carro vero.
Per un modello che conta, il descrittore.

**Le zone e le parti.** Una zona nomina le sue parti (`parts`) o le riconosce
dal nome (`keywords`); le parti che nessuna zona prende vanno con la madre (il
ventilatore dentro il motore), la radice nella prima zona. Perché una parte
abbia la sua temperatura deve esistere nel rig: la libreria tiene i nodi che
le zone nominano o riconoscono, anche quelli delle zone di serie ("engine",
"motore", "exhaust", "wheel", "nozzle"...), come fa con quelli delle
articolazioni.

**Anche senza attore.** La termica gira per **tutte** le entità del registro
(un motore si scalda anche fuori vista: quando l'auto entra nel raggio deve
già essere calda), una volta al secondo. Un'entità appena vista parte **a
regime** con le condizioni di adesso (non sappiamo da quanto il motore va);
quando arriva il suo modello (e il descrittore, o la grandezza vera) le zone
con lo stesso nome tengono la temperatura. Il vento nel punto costa il
terreno sotto: lo si chiede per chi ha un attore, le altre usano quello di
riferimento.

**Il tempo.** La termica va con l'orologio (`geo.Entities.ThermalSpeed` la
accelera: a 60 un motore si scalda in pochi secondi) e non con l'ora del cielo,
che si può spostare a salti: un salto di sei ore non deve cuocere un motore.
`geo.Entities.Thermal soak` porta tutto a regime con il cielo di adesso.

**L'uscita.** Per zona: temperatura ed emissività (`GetEntityThermal`), per i
sensori di dopo (Planck nella banda, l'atmosfera, il guadagno). Per vederla
subito, i **falsi colori**: ogni parte prende un materiale del colore della
temperatura della sua zona (la tavolozza "ferro" delle termocamere: nero,
viola, rosso, arancio, giallo, bianco). Il materiale è `M_GeoEntity` con la
luce propria (scalata con la luce della scena: di giorno 1 sarebbe nero) e la
tinta nera; se manca, quello delle scatole. Spegnendo, le parti tornano ai
loro materiali.

### 15.3 Cosa non è provato

Il codice Unreal (non si compila qui): il passo per entità, gli ingressi del
meteo e del cielo, i falsi colori. Lo strato puro sì: 45 test, con i valori
che si conoscono (sole a 60 gradi 919 W/m², cielo sereno a −3, la vernice
scura al sole 57 gradi con 20 d'aria, un mezzo spento di notte 6 gradi sotto
l'aria, il motore a 80 gradi in 7 minuti e a metà del suo calore in 26, lo
scarico a 290 gradi) e prove di mutazione (cambiando la linearizzazione di
T⁴ o il sole sulle facce di lato i test se ne accorgono). I codici IR delle
facce di OpenFlight (materiale per faccia) non diventano ancora zone: una
zona per parte basta per ora; i codici restano nel modello.

### 15.4 Il prossimo pezzo

M5: le collisioni e le interrogazioni. Le forme per parte (dal descrittore,
o le scatole delle parti), il test fra entità, il terreno, gli eventi; la
quota sotto un punto (HAT/HOT) e la linea di vista, che servono a CIGI.

---

## 16. Il quinto pezzo (M5): collisioni e interrogazioni

### 16.1 Dove sta

| | |
|---|---|
| `GeoEntities/Public/Models/Collision.h` | le forme (scatole, capsule; una sfera è una capsula lunga 0) per parte, nel mondo (`PlaceShapes`); i test a coppie (`OverlapBoxBox` con gli assi separatori, `OverlapCapsuleCapsule`, `OverlapBoxCapsule`), il segmento contro una forma (`SegmentShape`), la griglia (`FindPairs`), le forme da sole e dal descrittore (`AutoCollisionShapes`, `ParseCollisionSection`), la massa di serie, l'energia di un urto, gli eventi che si dicono una volta (`FContactTracker`) |
| `GeoEntities/Public/Entities/TerrainQuery.h` | il terreno: quanto si è sopra (HAT), il segmento che lo colpisce (a passi e bisezione), la normale (differenze finite) |
| `GeoEntities/Private/ModelLibrary/GeoModelLibrary.cpp` | le forme del modello: dalla sezione `collision` del descrittore o le scatole delle parti |
| `GeoEntities/Public/GeoEntitySubsystem.h` | le forme di ogni entità a schermo a ogni frame, chi tocca chi (e il terreno per aerei e munizioni), gli eventi (registro, `OnEntityCollision` per i Blueprint); `HeightOfTerrain`, `HeightAboveTerrain`, `TraceSegment`; `geo.Entities.Collisions`, `Shapes`, `HOT`, `HAT`, `LOS` |
| `Tools/StandaloneTests/geocollision_main.cpp` | 43 test: le forme a coppie (a mano e mille a caso contro la forza bruta), i segmenti, le forme del modello che seguono le parti, la griglia contro la forza bruta, l'energia, gli eventi, il terreno (HAT, il segmento, la normale di un pendio, la collina che toglie la vista) |

### 16.2 Decisioni prese scrivendo

**Accorgersi e dirlo, non rimbalzare.** La dinamica delle entità remote è
dell'host (DIS, CIGI): l'IG non le sposta mai. Una collisione è un
**evento**: chi, contro chi (o il terreno), dove, la velocità lungo la
normale, l'energia. Va nel registro, ai Blueprint (`OnEntityCollision`), e
andrà al danno (M6) e all'host (CIGI).

**Due forme bastano.** Scatole orientate (quasi tutto: scafi, ali,
torrette) e capsule (canne, fusoliere, pali; con lunghezza 0 sono sfere).
Con le capsule e le scatole i test esatti sono semplici e veloci; le mesh
vere per le collisioni sarebbero lente e non servono a un IG. Le forme
stanno nel sistema della loro parte e la **seguono** (`PlaceShapes` usa lo
stato del rig del frame: la torretta girata ha la sua scatola girata).

**Da sole o dal descrittore.** Senza indicazioni, la scatola della geometria
di ogni parte (che per un aereo con le ali è larga: abbastanza per sapere
che due aerei si sono toccati, non dove). Il descrittore (`collision`) dà
forme precise con le coordinate del rig, e la massa; `"auto": true` aggiunge
anche le scatole delle parti. Le entità senza modello da file usano le
scatole della tabella dei modelli; quelle con un asset di Unreal la scatola
del suo contenitore.

**I test.** Scatola contro scatola con il teorema degli **assi separatori**:
due convessi non si toccano se e solo se c'è un asse su cui le loro
proiezioni non si sovrappongono; per due scatole basta provarne 15 (le 3
facce di ognuna e i 9 prodotti degli spigoli). L'asse con la sovrapposizione
minima è la normale del contatto. Capsula contro capsula: i punti più vicini
di due segmenti (Ericson). Capsula contro scatola: la distanza dalla scatola
lungo il segmento è convessa, quindi una ricerca a sezione aurea trova il
punto più vicino. Mille coppie a caso sono confrontate con la forza bruta
(una griglia di punti dentro tutte e due): togliendo i 9 assi dei prodotti
il test se ne accorge.

**Chi è vicino a chi.** Una griglia di celle di 50 m sull'ECEF: ogni entità
entra nelle celle della sua sfera, e solo le coppie nella stessa cella con
le sfere che si toccano passano ai test veri. Le entità sono quelle **a
schermo** (entro il raggio degli attori, con il rig del frame): quelle
lontane non le disegniamo e l'host le conosce meglio di noi.

**Il terreno.** Un segmento contro la superficie **disegnata** (la stessa
delle auto appoggiate): a passi più corti delle maglie, poi la bisezione;
la normale dalle quote attorno. Un dente più stretto del passo può
sfuggire (il passo è una frazione del segmento, fra 2 e 30 m). Le
collisioni con il terreno si cercano per gli aerei e le munizioni non
appoggiati: un'auto sul terreno lo tocca sempre, e non è un urto.

**Gli eventi una volta.** Si dice quando due cose **cominciano** a toccarsi;
finché restano a contatto, niente; se si staccano e si ritoccano, di nuovo.

**L'energia** è quella che si perde se i due corpi, dopo, vanno insieme lungo
la normale: ½ μ v², con μ = mA mB / (mA + mB) (il terreno ha massa infinita).
Le masse vengono dal descrittore o sono di serie (un'auto di 4,5 m 1500 kg,
scalata con il cubo della grandezza): ordini di grandezza, per il danno.

**Le interrogazioni** (quelle che CIGI chiederà): la quota del terreno in un
punto (HOT), quanto un'entità sta sopra il terreno (HAT), il primo colpo di
un segmento contro il terreno e le entità (la linea di vista è "nessun
colpo"). Le forme di ogni frame restano in memoria: le interrogazioni non le
rifanno.

**Niente fisica di Unreal sulle entità.** Le tracce di Unreal non colpiscono
le entità (nessuna collisione sui componenti): le interrogazioni nostre sì,
e sono quelle che servono (CIGI, la linea di vista, la scelta di
un'entità). Muovere centinaia di corpi nella scena fisica a ogni frame
costerebbe senza servire.

### 16.3 Cosa non è provato

Il codice Unreal (non si compila qui). Lo strato puro sì: 43 test, con
prove di mutazione. I volumi di contenimento di OpenFlight non si leggono
(le scatole delle parti fanno lo stesso lavoro); gli edifici non sono
ancora fra le cose che un segmento colpisce (hanno le loro sagome: verranno
con i sensori).

### 16.4 Il prossimo pezzo

M6: il danno. Gli ingressi (i bit di DIS, i comandi, le collisioni di
questo pezzo), lo stato per entità e per parte, come si vede (lo switch del
danno, il materiale bruciato, fumo e fuoco), il calore (la termica di M4).

---

## 17. Il sesto pezzo (M6): il danno

### 17.1 Dove sta

| | |
|---|---|
| `GeoEntities/Public/Models/Damage.h` | il danno del modello (lo switch con una maschera per livello, la robustezza, le parti che volano via, i punti del fumo e del fuoco, i minuti dell'incendio), di serie o dal descrittore (`damage`); lo stato (salute per parte, livello, da quando è distrutta); gli urti; il livello dalla salute; come si vede (`DamageLook`) |
| `.../Models/Effects.h` | gli sbuffi (fumo, fuoco; poi scarico, polvere, scie): l'emettitore, la vita, la salita, il vento, la grandezza, l'opacità; i detriti: gravità, rimbalzi, attrito, rotazione |
| `.../Models/Thermal.h` | in più: il fuoco sulle superfici (`FirePowerPerArea`) |
| `GeoEntities/Public/GeoEntitySubsystem.h` | il danno di ogni entità (anche senza attore), dagli urti di M5 e dai comandi; a ogni frame lo switch, l'annerito, le parti che volano via, fumo e fuoco; i detriti; il motore spento e le articolazioni bloccate quando è distrutta; `geo.Entities.Damage` |
| `GeoWorldEditor/Private/GeoTerrainMaterialFactory.cpp` | `M_GeoEffect`: gli sbuffi traslucidi con i bordi morbidi |
| `Source/GeoTiles/TestData/blender_tank.geoworld.json` | in più: il danno del carro (la torretta vola via, fumo e fuoco dal retro) |
| `Tools/StandaloneTests/geodamage_main.cpp` | 30 test: il danno di serie e dal descrittore, la salute e il livello, gli urti, si sale solo, il protocollo, fumo e fuoco e la durata dell'incendio, gli sbuffi, i detriti |

### 17.2 Decisioni prese scrivendo

**Il peggiore fra protocollo e noi.** DIS dice il livello nei bit di aspetto
(e il fumo e le fiamme); noi lo deduciamo dagli urti. Si vede il peggiore dei
due. Il nostro sale soltanto: un'entità non si ripara da sola
(`geo.Entities.Damage <entità> reset` sì; il protocollo, se dice ancora un
danno, vince).

**La salute per parte.** Un urto di energia E su una parte le toglie E/T di
salute (T, la robustezza: dal descrittore o 50 J per chilo di massa: un'auto
di 1500 kg regge 75 kJ per parte), e alla radice la metà (l'urto passa allo
scafo). Il livello viene dalla salute: la radice conta di più, una parte
persa fa almeno "medio", la radice a zero (o la media sotto un quinto) è
"distrutta". Due auto a 10 m/s (37,5 kJ): danno leggero. Un aereo nel
terreno (15 MJ): distrutto.

**Come si vede.** Prima lo **switch del danno** del modello, se c'è (molti
OpenFlight hanno "damage" con la versione intatta e quella distrutta): una
maschera per livello, dai nomi o dal descrittore. Poi il materiale che si
**annerisce**: per l'entità danneggiata si fanno copie dei suoi materiali
(gli altri con lo stesso modello restano puliti) con la tinta sempre più
scura; le scatole prendono il colore della fazione più scuro. I falsi colori
della termica, se accesi, hanno la precedenza.

**Fumo e fuoco.** Dal livello medio il fumo (sottile), quando è distrutta il
fuoco per qualche minuto (dieci, o quanto dice il descrittore) con il fumo
fitto e nero, poi solo fumo. Escono da punti del modello (il descrittore, o
l'alto del modello). Sono **sbuffi**: un emettitore li fa nascere a un ritmo,
ognuno sale (il fumo è caldo), si allarga, segue sempre di più il vento e
svanisce; in Unreal ogni sbuffo è una sfera del motore con `M_GeoEffect`
(traslucido, i bordi che si sfumano con la Fresnel: sembra una nuvoletta).
Pochi sbuffi grandi (24 per il fumo, 16 per il fuoco: se ne servirebbero di
più, crescono) bastano per una colonna vista da centinaia di metri. Le
posizioni sono nell'ECEF e si portano in Unreal a ogni frame: il rebase non
le sposta. Il fuoco ha la luce propria, scalata con la luce della scena.

**Le parti che volano via.** Quando è distrutta, le parti del descrittore
(di serie: la torretta, se il modello la ha come parte) si nascondono e
nascono **detriti**: la stessa mesh (con le figlie attaccate, come nel
modello), la velocità dell'entità più un salto in su di 9–14 m/s e un po' di
lato, una rotazione a caso. Cadono, rimbalzano sul terreno disegnato
perdendo velocità (restituzione 0,3, attrito 0,5), si fermano, e dopo cinque
minuti se ne vanno. Un attore rifatto (l'entità è uscita e rientrata nel
raggio) non li rilancia. Non sono entità del registro: sono solo da vedere.

**Il calore.** Mentre brucia, ogni zona termica riceve 20 kW per metro
quadro (la parte del calore dell'incendio che finisce nella lamiera): lo
scafo di un'auto sale a 340 gradi in dieci minuti, e un'ora dopo è ancora
40 gradi sopra l'aria. Distrutta, il motore è spento (anche se il protocollo
dice il contrario) e le articolazioni si bloccano dove sono.

### 17.3 Cosa non è provato

Il codice Unreal (non si compila qui): l'annerito, gli sbuffi, i detriti.
Lo strato puro sì: 30 test più il fuoco nella termica. Il "modello
alternativo" della tabella per il distrutto (un altro file) non c'è ancora:
lo switch e l'annerito coprono i casi comuni.

### 17.4 Il prossimo pezzo

M7: le luci e la visibilità (luci di navigazione, punti luce dei modelli, la
dimensione minima in pixel), l'assetto sul terreno e sulle onde, gli effetti
del moto (scarico, polvere, scie): gli sbuffi di questo pezzo.

---

## 18. Il settimo pezzo (M7): luci, visibilità, assetto, effetti del moto

### 18.1 Dove sta

| | |
|---|---|
| `GeoEntities/Public/Models/Visibility.h` | le luci (`FEntityLight`, `DefaultLights` per aerei, veicoli, navi; i punti luce del modello; la sezione `lights` del descrittore; `IsLightOn` con i lampeggi; `NightLightSwitches` quando il protocollo tace); i pixel (`ProjectedPixels`, `MinimumPixelDiameter`); il piano per quattro punti (`GroundPlane`); le scie (`ContrailForms`) |
| `.../Models/Effects.h` | in più: lo scarico, la polvere, le scie di condensazione, la scia delle navi |
| `.../Entities/EntityRegistry.h` | in più: `bAppearanceKnown` (il protocollo manda le luci, o le decide la notte) |
| `GeoEntities/Public/GeoEntitySubsystem.h` | le luci di ogni entità a schermo (puntini con la dimensione minima in pixel, i lampeggi, al più dodici fari di Unreal vicini di notte), il puntino da lontano, l'assetto sul terreno e sulle onde in `ComputeTransform`, gli effetti del moto; `geo.Entities.Lights`, `Attitude`, `MotionEffects` |
| `Tools/StandaloneTests/geovisibility_main.cpp` | 22 test: le luci di serie (rossa a sinistra), i lampeggi, il descrittore, i punti luce, i pixel, il piano per quattro punti (salita, lato, buca), le scie, gli effetti del moto |

### 18.2 Decisioni prese scrivendo

**Le luci come puntini.** Una luce di navigazione vista da 5 km è un punto:
non illumina niente, deve solo vedersi. Ogni luce è una sfera del motore
con `M_GeoEffect` (luce propria, scalata con la luce della scena),
attaccata all'attore, con la **dimensione minima di 2,5 pixel**: il suo
diametro è il più grande fra quello vero (40 cm) e quello che a quella
distanza fa 2,5 pixel. Come i lampioni e le stelle. Solo i fari che
illuminano davvero (atterraggio, auto) diventano luci di Unreal (spot,
senza ombre), e solo per le entità vicine (600 m), di notte, al più dodici
in tutto: le luci dinamiche costano.

**Quali luci.** Le regole: un aereo ha la rossa a **sinistra** (y negativo
nell'attore), la verde a destra, la bianca in coda, l'anticollisione rossa che
lampeggia sopra e sotto (sfasate), i flash bianchi alle estremità delle ali,
i fari di atterraggio; un veicolo i fari davanti, le rosse dietro, gli stop;
una nave la testa d'albero, le luci di via, la poppa. Messe sul contenitore
del modello (le estremità delle ali sono gli estremi di destra e sinistra).
Il descrittore (`lights`) le sostituisce; i punti luce del file (OpenFlight,
glTF) si aggiungono, del loro colore.

**Chi le accende.** DIS lo dice nei bit di aspetto: allora sono le sue
(`bAppearanceKnown`). Se il protocollo tace (la memoria condivisa, CIGI):
di notte (il sole sotto i −3 gradi) navigazione, fari e luci posteriori;
l'anticollisione sempre; i fari di atterraggio per gli aerei bassi (sotto i
1500 m) e lenti (sotto i 90 m/s). Un'entità distrutta è buia.

**Da lontano.** Sotto i 3 pixel il modello sparirebbe: si accende un puntino
del colore della fazione, largo 3 pixel. Il campo visivo e le righe dello
schermo vengono dalla camera del Play (60 gradi su 1080 righe se non c'è).

**L'assetto sul terreno.** Chi sta appoggiato prende dal terreno anche la
pendenza: la quota del suolo in quattro punti (davanti e dietro a 0,4 della
lunghezza, a sinistra e a destra a 0,4 della larghezza, girati con la sua
imbardata), il piano dei minimi quadrati, e da lì la quota del centro, il
beccheggio e il rollio. Dieci volte al secondo (quattro quote costano), con
uno smussamento: una buca non fa saltare il mezzo. L'imbardata resta quella
del protocollo.

**Le navi sulle onde.** Le onde sono quelle che il materiale dell'acqua
disegna (`FWaveField`, le stesse coordinate nord/est del mondo di Unreal):
l'altezza di Gerstner nei quattro punti dello scafo dà il sussulto (la
media), il beccheggio e il rollio, che si sommano a quelli del protocollo.
Uno scafo lungo media da solo le onde corte: una portaerei non balla come
una barca.

**Gli effetti del moto** sono gli sbuffi di M6 con altri numeri: lo scarico
(un motore acceso, tenue), la polvere dietro un mezzo di terra che corre
(dai 4 m/s, niente sul bagnato: il meteo dice quanto è bagnato il suolo), la
scia di condensazione degli aerei (motore acceso, sopra gli 80 m/s, aria
sotto i −40 gradi: il criterio di Schmidt-Appleman senza l'umidità, che non
sappiamo; gli sbuffi restano dove nascono e la scia è una riga lunga
chilometri), la scia bianca delle navi.

### 18.3 Cosa non è provato

Il codice Unreal (non si compila qui): i puntini delle luci, i fari, il
puntino da lontano, l'assetto, gli effetti del moto. Lo strato puro sì: 22
test. La scia di condensazione non guarda l'umidità; la scia delle navi è
fatta di sbuffi (la schiuma vera sulla superficie dell'acqua sarebbe del
materiale dell'acqua).

### 18.4 Il prossimo pezzo

I modelli sono finiti (M1–M7). Poi i protocolli: CIGI (l'adattatore UDP con
i suoi pacchetti, che userà le articolazioni, i componenti, le richieste di
quota e di linea di vista), DIS (le PDU di stato in ingresso e in uscita),
HLA.
