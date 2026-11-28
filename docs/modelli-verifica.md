# Modelli (M1–M7) — come provare i modelli dai file

> Le decisioni sono in `docs/modelli-design.md` (le sezioni 12–18 dicono
> cosa c'è); il racconto per chi impara in `docs/manuale/21-modelli.md`.
> Le sezioni 0–9 sono il primo pezzo (OpenFlight, OBJ), la 10 il secondo (glTF,
> animazioni, conversione), la 11 il terzo (le articolazioni), la 12 il quarto
> (la termica), la 13 il quinto (collisioni e interrogazioni), la 14 il sesto
> (il danno), la 15 il settimo (luci, assetto, effetti del moto). Prima
> serve la Fase 7 funzionante (`docs/fase7-verifica.md`): le entità devono
> già muoversi come scatole.

## 0. Cosa è già provato qui, senza Unreal

**C++** (`geomodels_tests`, 48 controlli):

1. **la matematica e gli assi**: l'inversa di una trasformazione con scala; la
   conversione da OpenFlight all'attore (l'avanti +Y va in +X, l'alto +Z resta
   +Z, determinante −1: è una riflessione); gli assi scritti a mano nelle regole
   (`-z`, `Y`; `w` è un errore);
2. **SGI**: un'immagine grezza 2×2 a tre canali (letta dall'alto in basso, al
   contrario del file), una RLE a quattro canali, file rotti che non fanno
   danni;
3. **i percorsi**: `\` e `/`, `..`, la texture nominata con il percorso di
   un'altra macchina (`D:\Lavoro\Texture\mimetica.rgb`) trovata in
   `textures/` accanto al modello, e per nome in tutta la cartella;
4. **OBJ**: un cubo con due materiali, una texture, un vetro (trasparente ed
   emissivo), i colori; nell'attore i triangoli guardano fuori (calcolato con
   le coordinate) e le normali escono dal cubo; l'alto del file (+Y) è l'alto
   dell'attore, l'avanti (−Z) è il suo avanti (+X); le V girate; `yaw 90` lo
   gira a destra;
5. **OpenFlight**, un carro scritto byte per byte dalla specifica 16.4, in
   piedi: l'intestazione, i palette (colori, texture, materiali), la
   gerarchia, un **DOF** (la torretta, con i limiti), uno **switch** (intatto /
   distrutto), un **LOD** (1000 piedi = 304,8 m), una **sequenza**, una
   faccia nascosta, una trasparente, una a due facce, un codice IR, due punti
   luce, una **mesh** a strisce, un'**istanza** usata due volte, un
   **riferimento esterno** (un altro `.flt`, in metri). Nell'attore: il cubo di
   10 piedi è alto 3,048 m con la faccia di sopra a 1,524 m; i triangoli dello
   scafo guardano fuori; **imbardata +90 del DOF: la canna va a sinistra** (gli
   angoli di OpenFlight sono matematici); il beccheggio oltre il limite si
   ferma; lo switch e il LOD accendono e spengono le parti giuste;
6. **il caricatore e la tabella**: `.fbx` e `.ive` danno un errore che dice
   come convertirli; un `.flt` che non è OpenFlight è un errore, non un
   crash; le regole `file` con le correzioni (`F16/f16.flt yaw 90`,
   `"auto rossa/auto.obj" scale 0.01 up z forward x`), con gli errori di riga.

Quello che **non** è provato: tutto quello che passa per Unreal (il thread di
lavoro, le texture, le mesh, i materiali, le parti, i LOD dalla camera), e i
**file veri** del tuo database. È il lavoro di questa pagina.

## 1. Compilare e creare i materiali

1. Compila. Il modulo `GeoEntities` ha tre dipendenze nuove
   (`MeshDescription`, `StaticMeshDescription`, `ImageWrapper`): se Visual
   Studio non le vede, rigenera i file del progetto.
2. Nell'editor, una volta:

   ```
   geo.Imagery.CreateMaterial
   ```

   Crea (fra gli altri) `M_GeoEntity`, `M_GeoEntityMasked` e
   `M_GeoEntityTranslucent` in `/GeoWorld/Materials`. Il registro deve
   elencarli senza righe rosse. Senza, i modelli escono grigi e senza texture,
   e `geo.Entities.Models` lo dice in rosso.

## 2. Prima di Unreal: `geomodel_info`

Il primo controllo su un modello del tuo database, senza aprire niente:

```bat
cmake -S Plugins/GeoWorld/Tools/StandaloneTests -B build
cmake --build build --target geomodel_info
build\Debug\geomodel_info.exe D:\db\Models\F16\f16.flt D:\db\Models
```

Il secondo argomento è la cartella dove cercare le texture per nome (come
`geo.Entities.ModelFolder`). Stampa il formato e la versione, gli avvisi,
l'albero dei nodi (DOF con origine e limiti, switch con le maschere, LOD con
le distanze, sequenze, riferimenti esterni), i materiali con i codici IR, le
texture **trovate o no**, e il rig: le parti, i triangoli, le misure in metri
(avanti, destra, alto).

Da guardare:

- **le misure**: un F-16 è lungo ~15 m e largo ~10. Se dice 49 × 31, il
  file è in piedi e l'unità dell'intestazione è sbagliata (succede): `scale
  0.3048` nella regola. Se dice 1500 × 1000, centimetri: `scale 0.01`;
- **le texture NON TROVATE**: guarda dove le cerca (sezione 12.2 di
  `modelli-design.md`); di solito basta che la cartella dei modelli le
  contenga, in qualsiasi sottocartella;
- **gli avvisi**: record sconosciuti, riferimenti esterni che mancano. Un
  avviso non ferma la lettura, ma dice cosa manca;
- **i nomi dei DOF e degli switch**: servono per `geo.Entities.Dof` e
  `geo.Entities.Switch`.

Se un file vero dà un errore o misure assurde, mandamelo (o mandami l'uscita
di `geomodel_info`): i test sono fatti dalla specifica, un database vero avrà
le sue varianti.

## 3. Una freccia, per controllare gli assi

Prima dei modelli veri, un modello di cui sappiamo tutto. In una cartella
**fuori dal progetto**, per esempio `D:\ModelliProva\freccia\`, scrivi due
file di testo.

`freccia.obj` (OBJ: avanti −Z, alto +Y):

```
mtllib freccia.mtl
v -1 0 2
v  1 0 2
v  0 0 -3
v  0 0 2
v  0 1.5 2
v  0 0 0
usemtl rosso
f 1 2 3
usemtl blu
f 4 6 5
f 4 5 6
```

`freccia.mtl`:

```
newmtl rosso
Kd 1 0 0
newmtl blu
Kd 0 0 1
```

È un triangolo rosso lungo 5 m, con la **punta in avanti**, e una pinna blu
**in alto**, sul fondo. Il triangolo è a una faccia: si vede da sopra, non da
sotto.

Poi il file della tabella, per esempio `Config/entita.txt`:

```
1.1.105.81    freccia/freccia.obj
```

e nella console (con il generatore acceso e `geo.Entities.Listen`, come in
`fase7-verifica.md`):

```
geo.Entities.ModelFolder D:\ModelliProva
geo.Entities.Models Config/entita.txt
```

Atteso: le quattro auto diventano frecce (per un attimo restano scatole: il
modello si legge su un altro thread). `geo.Entities.Models` elenca la regola e
il modello letto: `OBJ, 1 parti (0 DOF, 0 switch), 3 triangoli, lungo 5.0 m`.

Da guardare:

1. **La punta va dove va l'auto.** Con `geo.Entities.Debug 1` la linea verde
   esce dalla punta. Se esce dal fondo, l'avanti è girato (un errore nostro,
   non del file: dimmelo);
2. **La pinna è in alto** e il triangolo rosso **si vede dall'alto**. Se si vede
   solo da sotto, i triangoli sono girati al contrario (la riflessione da
   destra a sinistra, sezione 4 di `modelli-design.md`);
3. **Le correzioni**: `freccia/freccia.obj yaw 90` nella regola e di nuovo
   `geo.Entities.Models Config/entita.txt`: la punta va a **destra** della
   direzione di marcia. `scale 2`: lunga 10 m. `offset 0 0 3`: sollevata di
   3 m;
4. **Un file che non c'è** (`freccia/nonce.obj`): le auto restano scatole
   **magenta**, il nome dice "(modello non letto)", `geo.Entities.Models` dice
   perché.

## 4. I modelli veri

Copia (o lascia dov'è) il database e dai la cartella:

```
geo.Entities.ModelFolder D:\db\Models
geo.Entities.ModelInfo F16/f16.flt
```

`ModelInfo` dice in Unreal quello che `geomodel_info` dice fuori: formato,
misure, DOF con i limiti, switch, texture trovate e no, avvisi. Poi le regole:

```
1.2.105.1     F16/f16.flt
1.2.105.21    NH90/nh90.flt
1.1.105.81    Iveco/lmv.flt
```

(i nomi sono i tuoi). Da guardare:

1. **Il muso va dove va l'aereo.** Se l'aereo vola di fianco, il modello non
   guarda verso +Y di OpenFlight: `yaw 90` o `yaw -90`, o `forward x`. Se vola
   **all'indietro**, `yaw 180`;
2. **Le texture**: ci sono, dritte (non capovolte: l'origine delle UV di
   OpenFlight è in basso e la giriamo), ripetute dove il modello le ripete;
   quelle con l'alfa (alberi, griglie) tagliate, non nere;
3. **Le misure**: affianco alle scatole di prima, un F-16 è grande come
   `plane 15 10 5`;
4. **I LOD**: allontanandosi, il modello cambia dettaglio alle distanze che
   `geomodel_info` dice. Si scelgono quattro volte al secondo: un cambio
   può arrivare con un quarto di secondo di ritardo;
5. **Le parti nascoste**: lo switch del danno parte dalla maschera del file
   (di solito intatto); una sequenza gira con i tempi del file (sezione 11:
   il descrittore la può rallentare o spegnere);
6. **Il tempo**: `geo.Entities.Models` dice quanto ci ha messo ogni modello
   (`0.35 s`); il frame non deve fermarsi mentre legge (il file si legge su un
   altro thread; sul game thread si fanno le mesh, un modello per frame).

## 5. DOF e switch a mano

```
geo.Entities.Dof AEREO-1
```

Senza altri argomenti: l'elenco dei DOF e degli switch del modello di
quell'entità, con i limiti. Poi, con i nomi del tuo modello:

```
geo.Entities.Dof AEREO-1 canopy 0 30
geo.Entities.Dof ELICOTTERO rotor 45
geo.Entities.Switch AEREO-1 gear 1
```

I valori sono: imbardata, beccheggio, rollio (gradi), x, y, z (metri), **come
li intende OpenFlight**: l'imbardata positiva gira a **sinistra** (vista
dall'alto), al contrario della bussola. Oltre i limiti del modello ci si
ferma al limite: il comando risponde con i valori veri, dopo il limite.

Da guardare: la parte gira **attorno al suo perno** (la cerniera del tettuccio,
l'asse del rotore), non attorno al centro dell'aereo. Se gira attorno a un
punto sbagliato, è il caso da mandarmi con l'uscita di `geomodel_info`.

## 6. Il carico

```bat
geoworld demo-entities --crowd 2000
```

con la regola della freccia (o di un modello vero) per `1.1.105.81`. Il
modello si legge **una volta**: `geo.Entities.Models` deve elencarlo una volta
sola, e 400 attori lo condividono (una `UStaticMesh` per parte, non una per
attore).

## 7. A caldo

- `geo.Entities.ReloadModels`: rilegge tutti i modelli (dopo aver cambiato un
  file o una texture). Gli attori si rifanno.
- `geo.Entities.ModelFolder` con un'altra cartella: lo stesso, e le texture
  si cercano nella nuova.
- Il valore di partenza della cartella sta in **Project Settings → Plugins →
  GeoWorld - Entita' → Modelli → Model Folder**.

## 8. Le API più a rischio (se non compila)

| Dove | Cosa | Se non c'è |
|---|---|---|
| `GeoModelLibrary.cpp` | `UStaticMesh::BuildFromMeshDescriptions` con `FBuildMeshDescriptionsParams::bFastBuild` | è quello degli alberi (`GeoVegetationSubsystem.cpp`): copiare da lì |
| `GeoModelLibrary.cpp` | `IImageWrapperModule::DetectImageFormat`, `CreateImageWrapper`, `GetRaw(ERGBFormat::BGRA, 8, TArray64<uint8>&)`, `EImageFormat::TGA` | in 5.x `GetRaw` vuole `TArray64`; se `EImageFormat::TGA` non c'è, togliere la riga del TGA |
| `GeoModelLibrary.cpp` | `UE::Tasks::Launch`, `FTask::IsCompleted`, `TQueue<..., EQueueMode::Mpsc>` | come nella vegetazione e nelle nuvole |
| `GeoModelLibrary.cpp` | `CreateGeoRuntimeDataTexture` con le mip e il wrap | è di GeoCore (`Imagery/GeoRuntimeTexture.h`), lo usa l'ortofoto |
| `GeoEntitySubsystem.cpp` | `FMatrix` da righe (`FPlane`), `FTransform(FMatrix)` | in `AffineToTransform`: le righe sono le immagini degli assi |
| `GeoTerrainMaterialFactory.cpp` | `UMaterialExpressionVertexColor`, `BLEND_Masked`, `BLEND_Translucent`, `OpacityMaskClipValue`, `TwoSided` | come gli altri materiali della fabbrica |

## 9. Se qualcosa non torna

- **I modelli sono grigi**: mancano i materiali (sezione 1), o le texture
  non sono state trovate (`geo.Entities.ModelInfo`: "NON TROVATA").
- **Le texture sono capovolte**: un formato con l'origine delle UV diversa
  da quella dichiarata. Dimmi il formato e mandami il file: la correzione è in
  un punto solo (`BuildRig`).
- **Il modello si vede "da dentro"** (le facce davanti trasparenti, quelle
  dietro visibili): i triangoli girati al contrario. Se succede anche con la
  freccia, è un errore nostro; se succede solo con un modello, guarda se ha
  matrici con scala negativa (`geomodel_info` le stampa) e mandamelo.
- **Il modello è enorme o minuscolo**: le unità (sezione 2), `scale`.
- **Il modello è sotto terra o galleggia**: l'origine del file non è sotto le
  ruote. `offset 0 0 H` nella regola.
- **Resta una scatola**: il modello è ancora "in lettura" (il nome lo dice),
  oppure la regola non vale per quel tipo (`geo.Entities.List` dice il tipo e
  il modello di ogni entità).
- **Un `.fbx` o un `.ive`**: non si leggono (sezione 3 di `modelli-design.md`);
  il messaggio dice come convertirli. Un FBX si può anche importare
  nell'editor come asset e usare con una regola `/Game/...`.

---

## 10. Il secondo pezzo (M2): glTF, le animazioni, la conversione

### 10.0 Cosa è già provato qui, senza Unreal

**C++** (`geogltf_tests`, 50 controlli):

1. **JSON**: numeri, escape, coppie surrogate, il BOM; i numeri letti senza
   `strtod` (15 cifre giuste); i documenti sbagliati con riga e colonna; 300
   parentesi non fanno saltare lo stack;
2. **quaternioni, pose, curve**: il quaternione e la matrice d'accordo; da
   matrice a traslazione/rotazione/scala e ritorno; slerp per la via corta;
   una curva prima, durante e dopo;
3. **una freccia in `.gltf`** con il `.bin` accanto (con lo spazio nel nome,
   `%20`): l'avanti (+Z) diventa +X, l'alto (+Y) +Z, e **+X di glTF è la
   sinistra**; triangoli verso fuori; normali piatte calcolate quando
   mancano; le UV **non** girate; il colore lineare 0,25 diventa 128; i
   materiali PBR e quello di default (metallo 1);
4. **un carro in `.glb`**: la texture **dentro** il file; il ritaglio sotto
   0,3; una luce; la torretta parte animata, l'osso vuoto tolto con il suo
   canale; "gira" a 1 s porta la canna 60 gradi a **sinistra** attorno al
   perno; dopo la fine resta all'ultima chiave; "sali" a gradino; "cubica" a
   metà vale 0,75 (Hermite);
5. **uno scheletro**: la mesh nella posa di riposo, nella radice (la
   traslazione di 100 m del nodo della mesh si ignora, come vuole glTF);
6. **interi quantizzati** (short e byte normalizzati), una **striscia** con i
   triangoli dispari girati, un **ventaglio**, una parte **sparse**, le linee
   saltate;
7. **i file sbagliati**: Draco, glTF 1.0, `.glb` tagliato, accessor fuori
   dal buffer, indici oltre i vertici, `.bin` che manca, JSON rotto: un
   errore che dice cosa fare;
8. **la tabella**: `anim ruota`, e `anim` senza nome è un errore di riga;
9. **un `.glb` scritto da Blender** (`Source/GeoTiles/TestData/blender_tank.glb`):
   le misure, nessun triangolo girato, la torretta che con +90 gradi di
   Blender porta la canna a sinistra.

**Python** (`tests/test_modelconvert.py`, 11 test, con strumenti finti):
quale strumento per quale formato, il file convertito accanto o altrove, "già
aggiornato", `--force`, le copie con `--output`, lo strumento che manca (il
resto si converte), lo strumento che fallisce (con il motivo), le texture
che il `.flt` di `osgconv` nomina e non ci sono, `--dry-run`.

**Blender vero** (5.0.1, come modulo Python): lo script di `convert-models`
ha convertito un `.blend` e un `.fbx` con un'animazione; i due `.glb` danno lo
stesso carro e la stessa animazione.

Quello che **non** è provato: Unreal, `osgconv` e FBX2glTF veri, i glTF di
altri esportatori.

### 10.1 Rifare i materiali

```
geo.Imagery.CreateMaterial
```

I tre `M_GeoEntity*` hanno parametri nuovi (`Metallic`, `Roughness`,
`AlphaCutoff`, `IgnoreAlpha`): vanno rifatti. Senza, i modelli di M1 si vedono
come prima e quelli glTF senza metallo e rugosità.

### 10.2 Il carro di Blender in Unreal

Il file dei test è anche un modello: un carro verde di 6 m con la torretta
che gira. Nella tabella dei modelli (il percorso è quello del tuo
repository):

```
1.1.105.81    "D:/TestNewIG/Plugins/GeoWorld/Source/GeoTiles/TestData/blender_tank.glb" anim 0
```

Atteso: le quattro auto diventano carri, con la canna **in avanti** (dove
vanno), e la torretta che gira a **sinistra** di 90 gradi in 2 s e poi
ricomincia (l'animazione va da 0 a 90 e il loop salta indietro). Ogni carro
è in un punto diverso del giro. `geo.Entities.Models` dice
`glTF 2.0 (Khronos glTF Blender I/O v5.0.21), 2 parti (0 DOF, 1 animate, 0 switch), 1 animazioni, 148 triangoli`.

Poi, a mano:

```
geo.Entities.Animation AUTO-1                  l'elenco: 'torrettaAction', 2.04 s (gira, in loop)
geo.Entities.Animation AUTO-1 stop             si ferma dov'e'
geo.Entities.Animation AUTO-1 reset            torna a riposo (canna in avanti)
geo.Entities.Animation AUTO-1 0 once           un giro solo, poi resta girata a sinistra
geo.Entities.Animation AUTO-1 0 loop -1        all'indietro
geo.Entities.Animation AUTO-1 0 loop 0.25      quattro volte piu' piano
```

Da guardare: la torretta gira **sul suo perno** (il centro, a 1,9 m), non
attorno al centro del carro o all'origine del mondo; la canna non si stacca;
il carro non si vede "da dentro".

### 10.3 I glTF di prova del Khronos Group

Il Khronos Group pubblica i modelli di prova di glTF (su GitHub:
*glTF-Sample-Assets*). Ognuno prova una cosa; quelli utili qui, in `.glb`:

| Modello | Cosa guardare |
|---|---|
| `Duck` | la texture dentro il file, il verso (il becco in avanti: se guarda di lato, `yaw` nella regola: molti modelli non guardano verso +Z) |
| `BoxAnimated` | un'animazione: `geo.Entities.Animation <entità>` per l'elenco |
| `AlphaBlendModeTest` | i tre modi dell'alfa: opaco (l'alfa non conta), ritagliato (alla soglia giusta), trasparente |
| `MetalRoughSpheres` | metallo e rugosità: da opache a specchi |
| `TextureTransformTest` | `KHR_texture_transform`: le texture spostate, girate, scalate |
| `CesiumMan` | uno scheletro: l'omino fermo nella posa di riposo, e un avviso in `geo.Entities.ModelInfo` |

Prima di Unreal, `geomodel_info <file.glb>`: misure, animazioni, texture
"dentro il file", e la riga **triangoli girati contro le loro normali**, che
deve essere 0 (o quasi).

### 10.4 La conversione

Con Blender installato, in una cartella di prova con un `.fbx` o un `.blend`:

```bat
geoworld convert-models D:\ModelliProva --dry-run
geoworld convert-models D:\ModelliProva
```

Atteso: la prima dice cosa farebbe (e con quale strumento); la seconda scrive
il `.glb` accanto, e alla seconda volta dice "già aggiornati". Se dice
**MANCA blender**: `--blender "C:\Program Files\Blender Foundation\Blender 4.2lender.exe"`
(la tua versione). Con OpenSceneGraph installato, un `.ive` diventa `.flt`:
`geomodel_info` sul `.flt` deve mostrare i DOF e gli switch del modello
originale. Se dice che delle texture mancano, erano dentro il `.ive`.

Il carro di Blender si rifà anche da sé: `blender --background
--factory-startup --python Plugins/GeoWorld/Tools/StandaloneTests/make_blender_tank.py -- D:\ModelliProva`.

### 10.5 Le API più a rischio (se non compila)

| Dove | Cosa | Se non c'è |
|---|---|---|
| `GeoModelLibrary.cpp` | `EImageFormat::PNG`, `EImageFormat::JPEG` | sono i nomi dell'enum di `IImageWrapper.h` |
| `GeoModelLibrary.cpp` | `UMaterialInstanceDynamic::SetScalarParameterValue` | uso standard |
| `GeoTerrainMaterialFactory.cpp` | `MP_Metallic`, `UMaterialExpressionLinearInterpolate::ConstB`, `UMaterialExpressionMultiply::ConstB`, `UMaterialExpressionAdd::ConstB` | gli stessi usati dagli altri materiali della fabbrica |
| `GeoEntitySubsystem.cpp` | `FMath::Fmod`, `GetTypeHash(FEntityKey)` | `GetTypeHash` sta in `Entities/EntityState.h` |

### 10.6 Se qualcosa non torna

- **Un glTF troppo scuro e "metallico"**: senza `pbrMetallicRoughness` glTF
  vuole metallo 1 (la specifica). `geomodel_info` dice i valori per
  materiale.
- **Il modello guarda di lato**: l'avanti di glTF è +Z, ma molti esportatori
  lasciano il modello come l'hanno disegnato. `yaw 90`, `yaw -90`, `yaw 180`.
- **La torretta gira al contrario** rispetto a quanto ci si aspetta: gli
  angoli di glTF (e di Blender) sono matematici, positivi a **sinistra**. Il
  carro di Blender dei test lo fissa.
- **"nessuna animazione 'X'"** nel registro: il nome nella regola (`anim`) non
  è quello del file. `geo.Entities.ModelInfo` li elenca; il numero (`anim 0`)
  funziona sempre.
- **"la geometria è compressa"**: il file usa Draco o meshopt. Riesportalo
  senza compressione (o passalo da `convert-models` con Blender, che esporta
  senza).
- **Una persona ferma in posa**: lo scheletro non si anima (sezione 13.2 di
  `modelli-design.md`).

---

## 11. Il terzo pezzo (M3): le articolazioni

### 11.0 Cosa è già provato qui, senza Unreal

**C++** (`geoarticulation_tests`, 44 controlli):

1. **le convenzioni**: l'imbardata di DIS +90 porta l'avanti a **destra**, il
   beccheggio +30 lo alza, il rollio +90 abbassa l'ala destra; la stessa
   imbardata data a un DOF di OpenFlight diventa −90 (a sinistra per
   OpenFlight è positivo): la canna va a destra lo stesso;
2. **DOF e parti tenute**: i limiti del DOF tengono anche le articolazioni; un
   nodo che il descrittore nomina diventa una parte con il perno al centro
   della sua geometria (o dove dice il descrittore), e il suo moto si somma
   alla madre;
3. **le velocità** (le metriche pari di DIS) si integrano nel tempo; un passo
   di tempo enorme (una pausa) non fa saltare la parte;
4. **le regole**: il rotore accelera con il motore (costante di tempo 3 s) e
   rallenta da spento; la ruota fa un giro in `2πr` metri, al contrario in
   retromarcia; lo sterzo segue la curva della bicicletta equivalente, nei
   suoi limiti;
5. **curve e sequenze**: gradino, lineare, morbida; all'indietro; ferma dov'è;
   il fotogramma di una sequenza con l'ultimo più lungo, avanti e indietro, i
   giri finiti;
6. **la catenaria**: simmetrica, con la freccia giusta (300 m di campata, 8 m
   di freccia), la lunghezza giusta, estremi a quote diverse, il cavo teso
   quando è corto;
7. **attacchi e cavi** che seguono le loro parti;
8. **il descrittore**: letto (tutte le sezioni), sbagliato (le voci saltate
   con un avviso, il JSON rotto è un errore), automatico (rotori, eliche,
   ruote con il loro raggio, torretta, canna);
9. **il registro**: le articolazioni a pezzi si fondono, quelle complete
   sostituiscono; un'entità agganciata a un'altra sta 10 m davanti alla madre
   nei suoi assi e guarda alla sua destra;
10. **il descrittore d'esempio sul carro di Blender**
    (`TestData/blender_tank.geoworld.json` con `blender_tank.glb`): si
    aggancia senza avvisi; DIS 4096 a 90 e 4416 a 10 portano la volata a
    destra, alzata di 10 gradi attorno agli orecchioni (1 m davanti al centro
    della torretta); la canna si ferma a 20 gradi; la stazione 1 e il cavo
    dell'antenna girano con la torretta; il rinculo porta la volata 45 cm
    indietro.

Quello che **non** è provato: Unreal (la guida a ogni frame, i cavi, i
carichi), e DIS e CIGI veri (vengono dopo: qui le articolazioni arrivano dai
comandi).

### 11.1 Prima di Unreal: `geomodel_info`

```bat
geomodel_info D:\TestNewIG\Plugins\GeoWorld\Source\GeoTiles\TestDatalender_tank.glb
```

In fondo, **Il descrittore**: il file accanto (`blender_tank.geoworld.json`),
le articolazioni con la parte che muovono (`(MANCA)` se il nome non c'è),
la curva, la stazione, il cavo; e nel rig ogni parte con il suo contenitore
**nella radice** ("nella radice: avanti 1.00..5.00, destra -0.10..0.10, alto
1.80..2.00": la canna). Sono le coordinate da scrivere nel descrittore per i
perni e le stazioni. Per i tuoi modelli: se non c'è un descrittore, quello
**automatico** dice che cosa ha riconosciuto dai nomi; se non riconosce
niente, il descrittore è "vuoto": niente si muove da solo.

### 11.2 Il carro con il suo descrittore

La regola della sezione 10.2 **senza** `anim 0` (l'animazione del file si
somma alle articolazioni: per provarle meglio ferma):

```
1.1.105.81    "D:/TestNewIG/Plugins/GeoWorld/Source/GeoTiles/TestData/blender_tank.glb"
```

Poi:

```
geo.Entities.Dof AUTO-1                         in fondo: descrittore (il file), articolazioni, curva, attacco, cavo
geo.Entities.Articulate AUTO-1 dis:4107 90      torretta (4096 + 11, azimut) a 90: la canna va a DESTRA
geo.Entities.Articulate AUTO-1 dis:4429 10      canna (4416 + 13, elevazione) su di 10
geo.Entities.Articulate AUTO-1 dis:4429 35      si ferma a 20 (il limite del descrittore)
geo.Entities.Articulate AUTO-1 dis:4108 30      la VELOCITA' dell'azimut: la torretta gira a 30 gradi al secondo
geo.Entities.Articulate AUTO-1 cigi:1 -45       la parte 1 di CIGI (la torretta): 45 a sinistra
geo.Entities.Articulate AUTO-1 canna 0 5        a mano sulla parte: imbardata 0, beccheggio 5 (si somma)
geo.Entities.Curve AUTO-1 rinculo               la canna rincula e torna in 0,8 s
geo.Entities.Articulate AUTO-1 reset            tutto a riposo
```

Da guardare:

- la torretta gira **attorno al suo centro** e la canna la segue;
- la canna si alza **attorno agli orecchioni** (il suo attacco alla
  torretta), non attorno al suo centro: la volata sale, la culatta resta;
- il **cavo dell'antenna** (un filo scuro dal retro della torretta al retro
  dello scafo, con un po' di pancia) segue la torretta quando gira, e si
  allunga e accorcia senza staccarsi;
- dopo `dis:4108 30` la torretta continua a girare finché non la si ferma
  (`dis:4108 0`) o `reset`.

### 11.3 Un carico sulla stazione

```
geo.Entities.Store AUTO-1 1 2.9.105.1.1         sulla stazione 1 (il tetto della torretta) un'entita' 2.9...
geo.Entities.Dof AUTO-1                         "attacco 'mitragliatrice': stazione 1, parte 'torretta', porta 2.9.105.1.1.0.0"
geo.Entities.Articulate AUTO-1 dis:4107 90      il carico gira con la torretta
geo.Entities.Store AUTO-1 1 none                la stazione si vuota
geo.Entities.Store AUTO-1 reset                 tornano i carichi dei protocolli (nessuno, qui)
```

Il carico prende il modello dalla tabella come un'entità di quel tipo (senza
una regola: la forma di serie del dominio, una scatola). Una stazione senza
punto di attacco nel descrittore lo dice nel registro, una volta.

### 11.4 Rotori, ruote, sequenze dai tuoi modelli

Con un elicottero con un nodo "rotor" (o un descrittore con `"procedural"`):
il rotore **parte piano** quando l'entità appare (motore acceso di default) e
arriva ai suoi giri in qualche secondo. Con un veicolo con le ruote: le ruote
girano quando si muove, ferme quando è fermo, al contrario in retromarcia
(`geoworld demo-entities` fa muovere le auto). `geo.Entities.Dof <entità>`
dice per ogni regola i giri di adesso. Una sequenza di OpenFlight (le pale
sfocate, un lampeggiante) gira con i suoi tempi; nel descrittore
`"sequences": [{ "name": "...", "enabled": false }]` la spegne.

### 11.5 Le API più a rischio (se non compila)

| Dove | Cosa | Se non c'è |
|---|---|---|
| `GeoEntitySubsystem.cpp` | `FQuat::FindBetweenNormals` | `FRotationMatrix::MakeFromZ(Dir).ToQuat()` |
| `GeoEntitySubsystem.cpp` | `/Engine/BasicShapes/Cylinder.Cylinder` | è nel motore come il cubo; se non si carica, i cavi non si vedono (e nient'altro cambia) |
| `GeoEntitySubsystem.cpp` | `UMaterialInstanceDynamic::Create(Material, Actor)`, `FLinearColor(FColor)` | uso standard |
| `GeoEntitySubsystem.cpp` | `TArray::RemoveAll`, `ContainsByPredicate`, `FindByPredicate`, `AddDefaulted_GetRef` | uso standard |
| `GeoEntitySubsystem.cpp` | `USceneComponent::DestroyComponent` su un componente creato a runtime | uso standard |

### 11.6 Se qualcosa non torna

- **La torretta gira al contrario**: con DIS l'imbardata positiva è a
  **destra**. Se il modello gira a sinistra con `dis:4107 90`, nel descrittore
  `"sign": -1` su quell'articolazione (e mandami `geomodel_info`: per un DOF
  di OpenFlight il segno lo cambiamo noi, non dovrebbe servire).
- **La canna gira attorno al suo centro**: manca il `"pivot"` nel descrittore
  (le coordinate degli orecchioni nella radice: `geomodel_info`).
- **"la parte 'X' non c'è"** in `geo.Entities.Dof` (avviso del descrittore):
  il nome nel descrittore non è quello del modello. L'avviso elenca le parti;
  i nomi non badano alle maiuscole.
- **Una parte nominata non si muove, e il resto sì**: è un nodo senza
  geometria propria, o la geometria è in un nodo figlio; nomina quello.
- **Il descrittore non si legge**: un JSON rotto (la virgola dopo l'ultima
  voce è l'errore più comune) dà un avviso in `geo.Entities.Models` con riga
  e colonna, e si usa quello automatico.

---

## 12. Il quarto pezzo (M4): la termica

### 12.0 Cosa è già provato qui, senza Unreal

**C++** (`geothermal_tests`, 45 controlli):

1. **il mondo**: il sole a 60 gradi con il sereno (919 W/m² diretti), a 5
   gradi (240), di notte (niente), coperto (niente diretto, il 28% di
   diffuso); il cielo sereno a −3 con 15 gradi d'aria (Swinbank), coperto 2
   sotto l'aria; il suolo al sole più caldo dell'aria, di notte più freddo con
   il sereno; la convezione continua a 5 m/s e crescente; la temperatura di
   recupero (+38 a 300 m/s);
2. **il passo implicito**: un passo lunghissimo arriva allo stato
   stazionario; dallo stazionario un passo non si muove; un passo di un'ora
   non sorpassa; 10 minuti a passi di 1 s o di 10 s danno meno di un grado di
   differenza; nello stazionario esce la potenza che entra (il bilancio, al
   centesimo di watt);
3. **gli effetti**: la vernice scura al sole (57 gradi) più calda della chiara
   (31), con 20 d'aria; di notte con il sereno un mezzo spento a 4 gradi con
   10 d'aria (il **contrasto invertito**), con il coperto quasi all'aria; il
   motore a 80 gradi in 7 minuti, fermo a 90 (il termostato), lo scarico a
   290; spento, metà del calore in 26 minuti; il vento che porta lo scafo
   verso l'aria; le ruote che si scaldano andando; il pennacchio a 1500 che
   si raffredda a motore spento; la persona a 30 gradi; lo scafo della nave
   vicino all'acqua; l'aereo a 250 m/s alla temperatura di recupero;
4. **il descrittore**: la sezione `thermal` (numeri con l'esponente, `max_c`
   e `fixed_c`, i default di `when`, le voci sbagliate come avvisi); le zone
   delle parti (per nome, per parola, dalla madre); i nodi da tenere nel rig;
   il cambio di modello che tiene le temperature per nome; le zone di serie
   che scalano con la grandezza;
5. **i falsi colori**: nero sotto, bianco sopra, più chiari salendo.

E in `geoarticulation_tests`: la sezione `thermal` del descrittore d'esempio
sul carro di Blender (la torretta nello scafo, la canna nella sua zona).

Quello che **non** è provato: Unreal (il passo per entità, il meteo e il
cielo come ingressi, i materiali dei falsi colori).

### 12.1 Prima di Unreal: `geomodel_info`

In fondo, **La termica**: le zone del descrittore con le loro parti, o "zone
di serie del dominio" se il descrittore non ha la sezione. Una zona con
"parti: (nessuna)" ha la sua temperatura ma non si vede nei falsi colori (il
carro di Blender non ha un nodo "motore").

### 12.2 Le temperature

Con le entità in giro (`geoworld demo-entities`) e il cielo acceso:

```
geo.Entities.Thermal                     il mondo: sole, nuvole, quante entita'
geo.Entities.Thermal AUTO-1              le zone dell'auto: scafo, motore (90, al termostato), scarico, ruote
geo.Entities.Engine AUTO-1 off           spento a mano
geo.Entities.ThermalSpeed 60             un minuto al secondo
geo.Entities.Thermal AUTO-1              dopo una ventina di secondi il motore e' sotto i 60
geo.Entities.Engine AUTO-1 on            e risale: a 90 in qualche secondo (minuti veri)
geo.Entities.ThermalSpeed 1
geo.Entities.Engine AUTO-1 auto          torna al protocollo
```

Da guardare:

- la prima riga dice da dove vengono le zone (`di serie: veicolo terrestre,
  4.5 m`, o `descrittore`) e se il motore è acceso;
- la seconda il mondo dell'entità: l'aria (dalla temperatura del meteo e
  dalla quota), il cielo, il suolo, il sole, le nuvole in ottavi;
- di giorno lo scafo è sopra l'aria; di notte (`geo.Sky.Time 23`, sereno:
  `geo.Weather.Clouds 0`) e con il motore spento va **sotto** l'aria in
  qualche decina di minuti (`geo.Entities.ThermalSpeed 60` per non
  aspettare);
- con la pioggia (`geo.Weather.Rain`) le nuvole vanno a 8/8 e il cielo si
  scalda.

### 12.3 I falsi colori

```
geo.Entities.ThermalView 1               da -20 (nero) a 120 gradi (bianco)
geo.Entities.ThermalView 1 0 60          un intervallo stretto: si vedono le differenze dello scafo
geo.Entities.ThermalView 0               i materiali tornano
```

Atteso: le auto scure-viola con il motore giallo-arancio (la parte con il
nodo "engine"/"motore", se il modello ce l'ha; con le scatole tutta l'entità
è del colore della prima zona); il carro di Blender con il suo descrittore:
scafo e torretta di un colore, la canna di un altro. Di notte i colori
**brillano** (la luce propria), di giorno pure (è scalata con la luce della
scena). Spegnendo, ogni parte torna com'era (le scatole con il colore della
fazione).

Se tutto è **grigio illuminato** invece che luminoso: manca `M_GeoEntity`
(`geo.Imagery.CreateMaterial`); `geo.Entities.Thermal` lo dice.

### 12.4 Le API più a rischio (se non compila)

| Dove | Cosa | Se non c'è |
|---|---|---|
| `GeoEntitySubsystem.cpp` | `UGeoSkySubsystem::GetState().Bodies.SunTrue`, `GetSceneLux` | sono di GeoRender, pubblici |
| `GeoEntitySubsystem.cpp` | `UGeoWeatherSubsystem::GetCloudSettings`, `GetPrecipitationSettings`, `GetPrecipitationField().TemperatureAt`, `SampleWind`, `GetReferenceWind` | idem |
| `GeoEntitySubsystem.cpp` | `AActor::GetComponents<UStaticMeshComponent>(TArray&)`, `UMeshComponent::SetMaterial(Slot, nullptr)` | uso standard; `nullptr` toglie il materiale messo sopra |
| `GeoEntitySubsystem.cpp` | `MakeShared<const T, ESPMode::ThreadSafe>` | come per il descrittore |

### 12.5 Se qualcosa non torna

- **Tutte le entità alla stessa temperatura dell'aria**: la termica non gira
  (`geo.Entities.Thermal` dice 0 entità?) o il tempo è fermo
  (`geo.Entities.ThermalSpeed 0`).
- **Lo scafo di notte non va sotto l'aria**: il cielo è coperto (le nuvole, o
  la pioggia), o c'è vento forte (porta tutto all'aria): è giusto così.
- **Il motore non si vede caldo nei falsi colori**: il modello non ha un nodo
  che una zona riconosce. Nel descrittore, `"parts": ["nome del nodo"]` nella
  zona del motore (`geomodel_info` elenca le parti di ogni zona).
- **Un'entità appena apparsa è già calda**: si suppone a regime (sezione 15.2
  di `modelli-design.md`). `geo.Entities.Engine <entità> off` e il tempo
  accelerato per vederla raffreddarsi.

---

## 13. Il quinto pezzo (M5): collisioni e interrogazioni

### 13.0 Cosa è già provato qui, senza Unreal

**C++** (`geocollision_tests`, 43 controlli): due scatole compenetrate di
20 cm (profondità e normale giuste), staccate, una girata di 45 gradi che
tocca con lo spigolo; capsule parallele; una sfera contro una scatola (e a
ruoli scambiati la normale si gira); mille coppie a caso d'accordo con la
forza bruta; i segmenti contro scatole (anche girate), capsule (fianco e
calotta), da dentro, troppo corti; le forme del descrittore portate nel
sistema delle parti, che seguono la torretta quando gira; la griglia che
trova le stesse coppie della forza bruta su 400 entità; l'energia (due auto
a 10 m/s 37,5 kJ); gli eventi detti una volta; il terreno: HAT, il segmento
che lo colpisce a 100 m, la normale di un pendio del 50% (26,6 gradi), la
collina che toglie la vista a 100 m di quota e non a 1000, il terreno che
manca (nessun colpo). E in `geoarticulation_tests` la sezione `collision`
del carro d'esempio.

Quello che **non** è provato: Unreal.

### 13.1 Le forme

```
geo.Entities.Shapes 1                     disegna le forme di tutte le entita' a schermo (arancione)
geo.Entities.Shapes AUTO-1                l'elenco: scatole e capsule per parte, la massa
geo.Entities.Articulate AUTO-1 dis:4107 90   (con il carro di Blender) la scatola della torretta gira con lei
geo.Entities.Shapes 0
```

Da guardare: le scatole avvolgono le parti (le scatole della tabella per le
entità senza modello da file); seguono l'entità senza ritardo (sono rifatte
a ogni frame, dopo la posizione).

### 13.2 Le collisioni

Con `geoworld demo-entities` (o due entità mandate una contro l'altra):

```
geo.Entities.Collisions                   le ultime, con velocita' ed energia
geo.Entities.Collisions off               spente (e on)
```

Ogni collisione è una riga nel registro (`collisione: AUTO-1 contro
AUTO-2: 3.2 m/s, 8 kJ, a ...`), e una sola finché le due restano a
contatto. Un aereo che scende sotto il terreno disegnato: `contro
terreno`. Nei Blueprint: l'evento **On Entity Collision** del subsystem delle
entità.

### 13.3 Le interrogazioni

```
geo.Entities.HOT                          la quota del terreno sotto la camera
geo.Entities.HOT 45.07 7.68               in un punto
geo.Entities.HAT AEREO-1                  quanto sta sopra il terreno
geo.Entities.LOS camera AUTO-1            si vedono? o che cosa c'e' in mezzo
geo.Entities.LOS AUTO-1 AUTO-2
```

Da guardare: HOT confrontata con il riquadro della posizione (la quota del
suolo sotto la camera); la linea di vista bloccata da una collina fra la
camera e un'auto dall'altra parte, e da un'altra entità in mezzo (con il
nome della parte, se il modello è da file).

### 13.4 Le API più a rischio (se non compila)

| Dove | Cosa | Se non c'è |
|---|---|---|
| `GeoEntitySubsystem.h` | `DECLARE_DYNAMIC_MULTICAST_DELEGATE_FiveParams` con `const FString&` | come `OnLightningStrike` del meteo |
| `GeoEntitySubsystem.cpp` | `DrawDebugLine`, `DrawDebugSphere` | come le frecce del vento |
| `GeoEntitySubsystem.cpp` | `UStaticMesh::GetBounds()`, `FBoxSphereBounds::BoxExtent` | uso standard |
| `GeoEntitySubsystem.cpp` | `TArray<.., TInlineAllocator<8>>` | uso standard |

### 13.5 Se qualcosa non torna

- **Nessuna collisione fra due entità che si compenetrano**: sono a schermo
  tutte e due? (le collisioni sono solo fra quelle con un attore); hanno le
  forme? (`geo.Entities.Shapes <entità>`).
- **Collisioni fra entità vicine che non si toccano**: le scatole delle parti
  sono larghe (un aereo con le ali è una scatola grande): forme precise nel
  descrittore (`collision`).
- **La linea di vista attraversa una collina**: il passo del segmento è più
  largo del dente (segmenti molto lunghi); o la tile della collina non è
  caricata (il terreno che manca non blocca).

---

## 14. Il sesto pezzo (M6): il danno

### 14.0 Cosa è già provato qui, senza Unreal

**C++** (`geodamage_tests`, 30 controlli): lo switch del danno trovato dal
nome, con le maschere giuste per due e per tre maschere; la torretta che
vola via; il fumo dall'alto; il descrittore (maschere, robustezza, parti da
staccare, punti, minuti; gli avvisi); il livello dalla salute; un urto di
37,5 kJ su una parte che ne regge 75 (metà della parte, un quarto della
radice: leggero); un aereo nel terreno (distrutto, e da quando); si sale
solo; reset; il livello dato a mano; come si vede (il protocollo medio: fumo;
le fiamme del protocollo; distrutto da noi: dieci minuti di fuoco, poi fumo);
gli sbuffi (a regime ritmo × vita, salgono e vanno sottovento, si allargano,
compaiono in fretta e svaniscono piano, spariscono quando si smette, pochi
posti); i detriti (cadono da 10 m in 1,43 s, rimbalzano e si fermano,
lanciati scivolano finché si fermano, girando restano dritti). In
`geothermal_tests`: un'auto che brucia dieci minuti (340 gradi, un'ora dopo
ancora calda). In `geoarticulation_tests`: la sezione `damage` del carro
d'esempio.

Quello che **non** è provato: Unreal.

### 14.1 Rifare i materiali

```
geo.Imagery.CreateMaterial
```

Fa anche `M_GeoEffect` (il fumo e il fuoco). Senza, gli sbuffi sono sfere
opache grigie (e se ne vedono meno).

### 14.2 Il carro di Blender che brucia

Con la regola del carro (sezione 11.2) e il suo descrittore:

```
geo.Entities.Damage AUTO-1                    intatto; robustezza (dalla massa del descrittore, 42 t: 2100 kJ per parte)
geo.Entities.Damage AUTO-1 1                  leggero: un po' annerito
geo.Entities.Damage AUTO-1 2                  medio: piu' scuro, un filo di fumo dal retro
geo.Entities.Damage AUTO-1 3                  distrutto: la torretta (con la canna) salta via, fuoco e fumo nero
geo.Entities.Thermal AUTO-1                   lo scafo che si scalda (centinaia di gradi in qualche minuto)
geo.Entities.ThermalView 1 0 400              e lo si vede nei falsi colori
geo.Entities.Damage AUTO-1 reset              riparato: la torretta torna, il fumo si spegne
geo.Entities.Damage AUTO-1 hit canna 3000     un colpo di 3 MJ sulla canna
```

Da guardare:

- la torretta sale di una decina di metri girando, ricade, rimbalza e si
  ferma sul terreno (e dopo cinque minuti sparisce);
- il fumo sale e piega con il vento (`geo.Weather.Wind 10 270`: verso est);
  il fuoco è arancio e luminoso anche di giorno;
- con le entità a scatole (senza modello da file) il danno annerisce le
  scatole e il fumo esce dall'alto;
- un'entità che DIS dice distrutta (bit di aspetto) fuma; brucia solo se DIS
  dice "fiamme".

### 14.3 Gli urti che fanno danno

Due entità che si scontrano (sezione 13.2): il registro dice la collisione e,
se il livello cambia, `AUTO-1: danno leggero (37 kJ)`.

### 14.4 Le API più a rischio (se non compila)

| Dove | Cosa | Se non c'è |
|---|---|---|
| `GeoTerrainMaterialFactory.cpp` | `UMaterialExpressionFresnel::Exponent`, `UMaterialExpressionOneMinus::Input` | come gli altri nodi della fabbrica |
| `GeoEntitySubsystem.cpp` | `USceneComponent::SetUsingAbsoluteLocation/Rotation/Scale` | in UE5 sono questi (in UE4 `bAbsoluteLocation`) |
| `GeoEntitySubsystem.cpp` | `TFunction` ricorsiva (le figlie del pezzo che vola) | uso standard |
| `GeoEntitySubsystem.cpp` | `FMath::FRandRange`, `/Engine/BasicShapes/Sphere.Sphere` | uso standard |

### 14.5 Se qualcosa non torna

- **Il fumo è fatto di palle grigie**: manca `M_GeoEffect`
  (`geo.Imagery.CreateMaterial`).
- **Distrutto, ma niente vola via**: il modello non ha una parte "torretta"
  tenuta (o non è da file); nel descrittore `"detach": ["nome"]`
  (`geomodel_info` elenca le parti).
- **Lo switch del danno non cambia**: `geo.Entities.Damage <entità>` dice quale
  switch usa e con che maschere; se dice "nessuno", nel descrittore
  `"switch": "nome"` (gli switch sono in `geo.Entities.Dof`).
- **Il carro si annerisce anche dove non dovrebbe** (vetri, luci): l'annerito è
  per tutta l'entità; il materiale per parte viene con le luci (M7).

---

## 15. Il settimo pezzo (M7): luci, visibilità, assetto, effetti del moto

### 15.0 Cosa è già provato qui, senza Unreal

**C++** (`geovisibility_tests`, 22 controlli): le luci di serie di un aereo
(rossa a sinistra, verde a destra, bianca in coda, anticollisione, flash,
atterraggio che illumina), di un veicolo, di una nave, di una persona
(nessuna); l'anticollisione accesa 150 ms ogni secondo; i gruppi; le luci di
notte quando il protocollo tace; il descrittore; i punti luce del modello;
un aereo di 15 m a 20 km è 0,7 pixel; il puntino di 3 pixel; il piano per
quattro punti (in piano, in salita di 14 gradi, la destra più alta con il
rollio negativo, una buca); la scia sotto i −40; la polvere (non da fermi,
non sul bagnato), la scia delle navi, la scia di condensazione lunga quasi 2
km dopo 10 s a 200 m/s.

Quello che **non** è provato: Unreal.

### 15.1 Le luci, di notte

```
geo.Sky.Time 22                           notte
geo.Entities.Lights AEREO-1               l'elenco: quali luci, dove, quali sono accese
geo.Entities.Lights 0                     spente (e 1)
```

Da guardare (con `geoworld demo-entities`, o un aereo da DIS):

- l'aereo: rossa a sinistra, verde a destra (guardandolo da dietro: rossa a
  sinistra), bianca in coda; l'anticollisione rossa che lampeggia una volta al
  secondo sopra e sotto; i flash bianchi alle ali;
- da lontano le luci restano puntini (non spariscono) e il modello, sotto i
  3 pixel, diventa un puntino del colore della fazione;
- le auto vicine (entro 600 m) illuminano la strada con i fari; quelle
  lontane hanno solo i puntini;
- di giorno (`geo.Sky.Time 12`) restano accese solo le anticollisioni.

### 15.2 L'assetto

```
geo.Entities.Attitude 1                   (di serie)
```

Un'auto appoggiata (CIGI, o una regola con l'appoggio) su una strada in
salita o in costa: il muso segue la salita, il fianco la costa; `0` torna a
come era (solo la quota: l'auto resta orizzontale e affonda da una parte).
Una nave con il vento forte (`geo.Weather.Wind 15 270`): sale e scende e
rolla con le onde che si vedono.

### 15.3 Gli effetti del moto

```
geo.Entities.MotionEffects 1              (di serie)
geo.Weather.Wetness 0                     suolo asciutto: la polvere dietro le auto che corrono
geo.Weather.Wetness 1                     bagnato: niente polvere
geo.Weather.Temperature -10               al livello del mare: in quota fa -60, gli aerei veloci lasciano la scia
```

### 15.4 Le API più a rischio (se non compila)

| Dove | Cosa | Se non c'è |
|---|---|---|
| `GeoEntitySubsystem.cpp` | `USpotLightComponent`: `SetIntensityUnits(ELightUnits::Candelas)`, `SetOuterConeAngle`, `SetAttenuationRadius`, `SetCastShadows` | in UE5 ci sono tutti; se le unità mancano, togliere la riga (l'intensità e' allora in "unita' di Unreal") |
| `GeoEntitySubsystem.cpp` | `APlayerCameraManager::GetFOVAngle`, `UGameViewportClient::Viewport->GetSizeXY` | uso standard (`Camera/PlayerCameraManager.h`, `Engine/GameViewportClient.h`, `UnrealClient.h`) |
| `GeoEntitySubsystem.cpp` | `FGroundWeather::GetWetness`, `FWaveField::Displacement` | sono nostri (GeoRender) |

### 15.5 Se qualcosa non torna

- **Le luci sono palle grigie illuminate**: manca `M_GeoEffect`
  (`geo.Imagery.CreateMaterial`).
- **Rossa e verde scambiate**: il modello guarda all'indietro (correggi la
  regola con `yaw 180`: la rossa e' a sinistra dell'avanti dell'attore).
- **Le luci in posti strani** (le ali di un elicottero): sono messe sul
  contenitore del modello; nel descrittore `"lights"` con le posizioni vere
  (`geomodel_info` stampa il contenitore di ogni parte).
- **Un'auto che "trema" in salita**: la tile sotto cambia livello di
  dettaglio; l'assetto e' smussato, ma un salto grande di quota si vede.
