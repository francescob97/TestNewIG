# Capitolo 21 — I modelli: dai file del database alle parti che si muovono

> Come un aereo smette di essere una scatola: leggere un modello da una
> cartella qualsiasi (OpenFlight, OBJ, glTF), le sue texture, la sua
> gerarchia, le parti che si muovono (DOF, nodi animati) e quelle che si
> accendono e si spengono (switch, LOD), le animazioni dei file, e farne
> attori di Unreal senza fermare il frame; convertire i formati chiusi; e
> far muovere le parti da fuori: la torretta di DIS, il rotore che gira, il
> carrello che scende, un cavo, un missile sotto l'ala; sapere quanto è
> calda ogni parte, per i sensori IR; accorgersi di chi tocca chi, e di
> che cosa vede chi; il danno, con il fumo e il fuoco; e le luci, la
> pendenza del terreno, le onde, la polvere e le scie.
> Il capitolo di progetto è `docs/modelli-design.md`; come provarlo è in
> `docs/modelli-verifica.md`.

---

## L'idea in breve

Nel capitolo 20 le entità arrivano, si muovono, ma sono scatole. Un IG vero
disegna i **modelli del database** del cliente: centinaia di file `.flt`
(OpenFlight, il formato della simulazione da trent'anni), con le loro
texture `.rgb`, fatti con Creator o con altri strumenti, spesso su un'altra
macchina e con i percorsi di quella macchina.

Il lavoro si divide come in tutto GeoWorld:

1. lo **strato puro** (`GeoEntities/Public/Models/`): leggere i file, capire
   la gerarchia, portare tutto nelle convenzioni dell'attore. Nessun Unreal,
   48 test;
2. **Unreal** (`GeoEntities/Private/ModelLibrary/` e il subsystem delle
   entità): mesh, texture, materiali, un attore con le sue parti.

E come nella Fase 7 c'è un'osservazione che regge tutto: **i formati sono
tanti, il contenuto è uno.** Un albero di nodi; ogni nodo con una
trasformazione, forse della geometria (triangoli con materiale e texture),
forse un comportamento (si muove, si accende, cambia con la distanza).

---

## 21.1 Un modello fedele al file, e un rig da disegnare

Ci sono **due** rappresentazioni, e la differenza è il cuore del capitolo.

**`FModel`** (`Models/ModelData.h`) è **fedele al file**: l'albero dei nodi
com'è, la geometria nelle coordinate del formato (ma già in metri). Ogni
lettore riempie un `FModel` e basta: non sa niente di Unreal né
dell'attore.

**`FModelRig`** (`Models/ModelRig.h`) è **quello che si disegna**: tutto negli
assi dell'attore, in metri, con i triangoli girati dove serve, e con
pochissime **parti**.

```
.flt  ─┐
.obj  ─┼─> FModel (convenzioni del formato) ──BuildRig──> FModelRig (attore) ──> Unreal
.gltf ─┘                                       │
                                     l'UNICO punto di conversione
```

Perché due e non uno? Perché le conversioni (assi, mano, UV) sono **le**
trappole di questa fase, e una trappola si disinnesca solo se sta in un punto
solo, con il suo test. Se ogni lettore convertisse a modo suo, avremmo tre
posti dove sbagliare, e il terzo formato rifarebbe gli errori del primo.

---

## 21.2 Le trappole

| | OpenFlight | OBJ | glTF | Attore |
|---|---|---|---|---|
| avanti | +Y | −Z | +Z | +X |
| alto | +Z | +Y | +Y | +Z |
| mano | destra | destra | destra | **sinistra** |
| unità | nell'intestazione | metri (di solito) | metri | metri |
| origine delle UV | in basso | in basso | in alto | in alto |

### Trappola 1 — la mano

Un sistema destrorso e uno sinistrorso differiscono per una **riflessione**:
la matrice di passaggio ha determinante −1. Una riflessione inverte il verso
in cui si percorrono i vertici di un triangolo: quello che era antiorario
visto da fuori diventa orario. Se non si girano i triangoli, il motore pensa
che la faccia davanti sia quella di dietro, e si vede il modello **da
dentro**.

La regola di GeoWorld (la stessa degli alberi, capitolo 16): **nell'attore,
(B−A)×(C−A) punta fuori**. `BuildRig` controlla il determinante di ogni
trasformazione che applica (la conversione, ma anche le matrici dei modelli
con una scala negativa: le ali "a specchio") e gira i triangoli quando è
negativo.

Il test non si fida delle normali (potrebbero sbagliare nello stesso modo dei
triangoli): calcola (B−A)×(C−A) **dalle coordinate** e controlla che esca dal
centro del cubo.

### Trappola 2 — l'avanti non è garantito

"OpenFlight guarda verso +Y" è un'abitudine, non una legge. Molti modelli
guardano verso +X, alcuni verso −Y. Per questo ogni regola della tabella ha
le sue **correzioni**:

```
1.2.105.1     F16/f16.flt yaw 90
1.1.105.81    "auto rossa/auto.obj" scale 0.01 up z forward x
```

`yaw` è **positivo a destra**, come la bussola e come lo pensa chi guarda il
modello. Si applicano **dopo** la conversione degli assi: prima il formato
diventa attore, poi si corregge.

### Trappola 3 — gli angoli di OpenFlight sono matematici

Un DOF di OpenFlight con imbardata +90 gira **a sinistra** (in senso
antiorario visto dall'alto): è l'angolo della matematica, dall'asse x verso
l'asse y in un sistema destrorso. La bussola, DIS e CIGI girano a destra.

Il lettore e il rig **non** cambiano il segno: un DOF ha i valori del file, con
i limiti del file, e `geo.Entities.Dof` li prende così. Il passaggio fra i
due mondi sta nella tabella delle articolazioni (M3), dove si dirà "la
torretta di questo carro è il DOF `turret`, e l'angolo di DIS va cambiato di
segno". Un test lo fissa: imbardata +90, la canna va a sinistra.

### Le unità e le UV

Le **unità** di OpenFlight sono nell'intestazione (metri, chilometri, piedi,
pollici, miglia nautiche) e si convertono subito, nel lettore: sono un fatto
del file, non una convenzione. Un modello "in piedi" con l'intestazione
sbagliata (succede) si corregge con `scale 0.3048`.

Le **UV**: OpenFlight e OBJ mettono (0, 0) in basso a sinistra
dell'immagine, Unreal in alto a sinistra. Si gira la V: `v' = 1 − v`. Le
immagini, intanto, si decodificano dall'alto in basso (il decodificatore SGI
le gira: il formato le scrive dal basso).

---

## 21.3 OpenFlight in dieci minuti

Un file OpenFlight è una sequenza di **record**, in **big-endian**:

```
[opcode: 2 byte][lunghezza: 2 byte][contenuto...]
```

L'albero non è scritto con i figli dentro i genitori, ma con due record
speciali, **Push** (scendo di un livello) e **Pop** (risalgo):

```
Header
  Push
    Group "carro"
    Push
      Object "scafo"
      Push
        Face, Vertex List      <- un poligono
        Face, Vertex List
      Pop
      DOF "torretta"
      Push
        Object "torretta" ...
      Pop
    Pop
  Pop
```

Il lettore (`Models/OpenFlightReader.h`) tiene una **pila**: Push mette
l'ultimo nodo letto in cima, Pop lo toglie. Un nodo nuovo è figlio di quello
in cima. Un errore classico (l'abbiamo fatto e il test l'ha trovato): dopo un
Pop, "l'ultimo nodo letto" è di nuovo quello in cima alla pila, non quello
che si è appena chiuso, altrimenti il Push successivo attacca i figli al
posto sbagliato.

Prima della gerarchia ci sono le **palette**: colori, texture, materiali. Le
facce non scrivono "rosso" o "carro.rgb", ma un **indice** nella palette.
Anche i vertici stanno in una palette (il record Vertex Palette, con i suoi
offset) e le facce li nominano per posizione.

Le cose che la specifica dice in fretta e che contano:

- **i bit dei flag si contano dal più significativo**: "bit 0" è `0x80000000`;
- un record più lungo di 65535 byte continua in record di **continuazione**,
  che vanno attaccati al precedente;
- il **record di matrice** è a vettore riga (la traslazione nell'ultima
  riga): va trasposto per le nostre matrici a vettore colonna;
- le **istanze** (un pezzo definito una volta e usato in più posti, come le
  ruote) si **clonano** dove sono usate;
- i **riferimenti esterni** sono altri `.flt` (un pilota, un carico, un intero
  edificio): si leggono ricorsivamente, fino a 8 livelli, e si attaccano sotto
  il loro nodo;
- le facce **nascoste** e i **punti luce** non sono geometria; i punti luce
  restano da parte per le luci (M7), i **codici IR** delle facce e dei
  materiali per la termica (M4);
- un record che non conosciamo, seguito da un Push, diventa un **gruppo**:
  meglio un nodo senza significato che perdere i figli.

---

## 21.4 Il rig: parti solo dove servono

Un modello di OpenFlight ha spesso **centinaia** di gruppi e oggetti:
l'organizzazione di chi l'ha fatto ("ala sinistra", "carrello", "insegne").
Se ognuno diventasse un componente di Unreal, ognuno avrebbe il suo costo di
disegno, la sua trasformazione da aggiornare, il suo posto nella scena. Con
400 entità a schermo sarebbero decine di migliaia di componenti.

Ma un gruppo che **non si muove e non si spegne** non ha bisogno di esistere
nel disegno: la sua trasformazione si può **cuocere nei vertici**. Il rig tiene
una parte solo per:

- la **radice**;
- ogni **DOF** (si muove);
- ogni figlio di **switch**, ogni **LOD**, ogni fotogramma di **sequenza** (si
  accende e si spegne).

Tutto il resto finisce nella parte più vicina sopra di lui. Il carro dei test
(gruppi, oggetti, matrici, una torretta, uno switch, un LOD, una sequenza)
diventa 8 parti. Ogni parte ha le sue **sezioni**, una per materiale, e le
**condizioni** per essere visibile: quale figlio di quale switch, fra quali
distanze.

---

## 21.5 Un DOF: Prima · Moto · Dopo

Un DOF di OpenFlight è un nodo che si muove, con un **suo** sistema di
riferimento: un'origine (il perno), un asse x, un piano xy. La torretta di
un carro ha l'origine al centro della ralla e l'asse z verso l'alto; il
tettuccio di un aereo ha l'origine sulla cerniera e l'asse x lungo la
cerniera.

Il moto avviene **negli assi del DOF**:

```
Moto(valori) = T(x, y, z) · Rz(imbardata) · Rx(beccheggio) · Ry(rollio) · S
```

ma la geometria della parte è scritta nel sistema della **madre**. Quindi:

```
trasformazione della parte = Prima · Moto(valori) · Dopo

Prima = (trasformazioni sopra) · Frame       dal DOF alla madre
Dopo  = Frame⁻¹ · (trasformazioni sopra)⁻¹  dalla madre al DOF
```

Leggila da destra: porta il punto nel sistema del DOF, muovilo lì, riportalo
indietro. Con i valori a zero `Moto` è l'identità, `Prima · Dopo` si
semplifica e la parte resta dov'era: **un modello a riposo si disegna com'è
stato fatto**. Il test della torretta lo controlla, e poi controlla che il
perno non si muova quando la torretta gira (il centro della ralla resta a
1,524 m di altezza).

I limiti del file (`imbardata −180..180`, `beccheggio −10..20`) valgono
sempre: `ClampDof` ferma il valore al limite.

---

## 21.6 Switch, LOD, sequenze

**Lo switch** ha N figli e alcune **maschere**: ogni maschera dice quali figli
sono accesi. Lo switch del danno ha di solito due maschere, intatto e
distrutto; quello del carrello, su e giù. Il rig tiene le maschere del file
e quella di partenza; lo **stato del rig** di ogni entità dice quale maschera
è accesa adesso (`geo.Entities.Switch`).

**Il LOD** (livello di dettaglio) ha due distanze, *switch in* e *switch out*,
e un **centro**: è visibile se la camera è fra le due distanze **da quel
centro**. Un modello ha di solito tre o quattro LOD, dal più ricco (vicino) al
più povero (lontano). La distanza si misura nel sistema del modello: la
camera si porta nel sistema dell'attore, poi in metri.

**La sequenza** è un'animazione a fotogrammi: un figlio per fotogramma (le
eliche in tre posizioni, la fiamma che tremola). Nel rig è uno switch con una
maschera per fotogramma; per ora si vede il primo, farla girare è M3.

---

## 21.7 Le texture: dove sono, e come si leggono

Un `.flt` nomina le sue texture con il percorso della macchina dove è stato
fatto: `D:\Progetti\db\tex\carro.rgb`. Sulla nostra macchina quel percorso
non esiste. `ResolveReferencedFile` (`Models/ModelFiles.h`) le cerca in
ordine:

1. com'è scritto (a volte funziona);
2. relativo al modello;
3. **il nome** accanto al modello;
4. nelle cartelle `textures`, `Textures`, `tex` accanto al modello;
5. nella cartella sopra;
6. **per nome in tutta la cartella dei modelli** (un indice fatto una volta).

Le maiuscole non contano (Windows non le distingue, e i database nati su
Windows le mescolano). Una texture che non si trova si conta e si dice; la
faccia resta del suo colore.

**Il formato SGI** (`.rgb`, `.rgba`, `.int`, `.inta`) è quello di OpenFlight,
nato sulle stazioni Silicon Graphics. È semplice: un'intestazione di 512 byte,
poi i canali **uno dopo l'altro** (tutto il rosso, poi tutto il verde...),
riga per riga **dal basso**, grezzi o compressi a corse (RLE). Unreal non lo
conosce: lo decodifica `Models/SgiImage.h`. Gli altri (PNG, JPEG, BMP, TGA...)
li decodifica l'`ImageWrapper` di Unreal.

---

## 21.8 In Unreal

### Due tempi

Leggere un modello vero vuol dire leggere un file da decine di megabyte, i
suoi riferimenti esterni, decine di texture. Sul game thread fermerebbe il
frame per secondi. Il lavoro si divide (`FGeoModelLibrary`):

```
thread di lavoro (UE::Tasks)               game thread (un modello per frame)
─────────────────────────────              ──────────────────────────────────
file, riferimenti esterni                  UTexture2D (con le mip già fatte)
FModel -> BuildRig                         istanze dei materiali
texture decodificate in BGRA, mip          una UStaticMesh per parte
                   └──── coda MPSC ────────┘
```

Il thread di lavoro non tocca niente di Unreal che viva sul game thread (gli
`UObject` si creano solo lì); il game thread non legge file. Fra i due, la
stessa coda MPSC delle entità.

La mesh si costruisce come quella degli alberi: una `FMeshDescription` per
parte, `BuildFromMeshDescriptions` con `bFastBuild`, che funziona anche nel
gioco impacchettato (senza l'editor).

### Uno per tutti

Un modello si legge **una volta**. La chiave è il file **più il testo della
regola**: lo stesso file con due correzioni sono due rig. Mesh, texture e
materiali sono condivisi fra tutte le entità con quella regola; ogni entità ha
solo il suo **stato del rig** (i valori dei DOF, le maschere degli switch).
Mille auto uguali: un modello, mille stati.

Mentre il modello arriva, l'entità ha le scatole del suo dominio; quando è
pronto, l'attore si rifà. Un modello che non si legge lascia le scatole in
magenta, e il nome dice "(modello non letto)".

### I materiali

Tre materiali, creati da `geo.Imagery.CreateMaterial`:

| | quando | |
|---|---|---|
| `M_GeoEntity` | il caso normale | opaco, una faccia |
| `M_GeoEntityMasked` | a due facce, o la texture ha l'alfa | ritagliato (alberi, reti, griglie) |
| `M_GeoEntityTranslucent` | il materiale è trasparente | vetri, cupole |

Il colore è **colore del vertice × texture × tinta**. Il colore del vertice
viene dal file (OpenFlight lo mette sulla faccia, OBJ sul materiale); è in
sRGB, e il materiale lo eleva al quadrato per tornare lineare (una buona
approssimazione della curva sRGB, e costa una moltiplicazione).

### L'attore

```
Root (posizione e assetto della Fase 7)
└─ "Modello" (scala 100: il rig è in metri, Unreal in centimetri)
   ├─ parte 0, radice     (UStaticMeshComponent)
   ├─ parte 1, DOF        (la sua trasformazione cambia con i valori)
   │  └─ parte 2 ...
   └─ ...
```

Le parti sono in metri sotto un componente scalato di 100: la conversione
delle unità sta in un componente, non in ogni vertice né in ogni
trasformazione. I LOD si scelgono quattro volte al secondo, con la scelta
degli attori. Nessuna collisione: arriva con M5.

### I comandi

| Comando | |
|---|---|
| `geo.Entities.ModelFolder [cartella]` | la cartella dei modelli, anche fuori dal progetto |
| `geo.Entities.ModelInfo <file>` | cosa c'è in un modello: misure, DOF, switch, texture trovate e no |
| `geo.Entities.ReloadModels` | rilegge tutto |
| `geo.Entities.Dof <entità> [dof] [imb] [becc] [rollio] [x y z]` | muove una parte (senza dof: l'elenco) |
| `geo.Entities.Switch <entità> <switch> <maschera>` | sceglie una maschera |
| `geo.Entities.Animation <entità> [animazione] [loop\|once] [velocità]` | fa girare un'animazione del file (21.11) |
| `geo.Entities.Models` | elenca anche i modelli letti, con i tempi e gli avvisi |

Fuori da Unreal, `geomodel_info <modello> [cartella]` (in
`Tools/StandaloneTests`) dice le stesse cose: è il primo controllo su un
modello nuovo.

---

## 21.9 Che cosa non si legge, e perché

**FBX** è un formato chiuso: l'SDK di Autodesk non si può ridistribuire in un
plugin, e il formato binario non è documentato. **IVE** (e `.osgb`) è il
formato binario **interno** di OpenSceneGraph: cambia con la versione della
libreria, nessuno lo legge fuori da OSG.

Scrivere un lettore "a tentativi" per formati così è un lavoro enorme che si
rompe alla versione dopo. Si convertono invece **una volta**, fuori da Unreal,
con gli strumenti di chi li ha fatti: `geoworld convert-models` (21.12). Il
caricatore li riconosce e dice il comando, invece di "formato sconosciuto".
Per un FBX resta anche la strada dell'editor: importarlo come asset e usare
il suo percorso `/Game/...` nella tabella.

---

## 21.10 glTF: il "JPEG del 3D"

glTF 2.0 è il formato aperto dei modelli del Khronos Group (quelli di OpenGL
e Vulkan). Due forme: `.gltf`, un testo JSON con accanto i dati binari
(`.bin`) e le immagini; `.glb`, tutto in un file (un pezzo JSON e un pezzo
binario).

### Come è fatto

Il JSON non contiene i numeri dei vertici: dice **dove trovarli**. È una
catena di quattro passi:

```
buffers       i byte (un .bin, un "data:" in base64, il pezzo binario del .glb)
  └ bufferViews     una fetta di un buffer (da dove, quanto, con che passo)
      └ accessors       come leggere la fetta: quanti elementi, di che tipo
                        (SCALAR, VEC2, VEC3, VEC4, MAT4), con che numeri
          └ meshes          le primitive: POSITION -> accessor 3, NORMAL -> accessor 4...
```

Un **accessor** può leggere float, ma anche interi (un byte, due byte) e
"normalizzati": un byte 255 vale 1,0, uno short 32767 vale 1,0. Così si
risparmia memoria (le UV in un byte ciascuna). Può anche essere **sparse**:
una base, più pochi elementi che cambiano.

Le **primitive** sono triangoli, o strisce (ogni vertice nuovo fa un
triangolo con i due prima, girando il verso a quelli dispari), o ventagli
(tutti attorno al primo vertice). Il lettore le porta tutte a triangoli.

Sopra c'è l'albero dei **nodi**: ognuno con una matrice, oppure con
traslazione, rotazione (un **quaternione**) e scala, e una mesh, e dei figli.

### Le convenzioni

| | glTF |
|---|---|
| avanti | +Z |
| alto | +Y |
| destra | **−X** (sì: +X è la sinistra) |
| unità | metri |
| UV | origine in **alto**, come Unreal |
| colori | **lineari** |

Le prime quattro righe le gestisce `BuildRig` come per gli altri formati.
Le UV non si girano: un test lo fissa, perché girarle "per abitudine" è
proprio l'errore da non fare. I colori lineari si scrivono nei vertici con la
**radice quadrata**, perché il materiale li eleva al quadrato (21.8): 0,25
lineare diventa 0,5 nel vertice, e torna 0,25.

### I materiali PBR

glTF descrive i materiali come li disegna un motore moderno (*physically
based rendering*): colore di base, **metallo** (0 plastica, 1 metallo),
**rugosità** (0 specchio, 1 opaco), luce propria, e come usare l'**alfa**:

- `OPAQUE`: l'alfa non conta;
- `MASK`: si ritaglia sotto una soglia (foglie, reti);
- `BLEND`: trasparente (vetri).

Metallo e rugosità diventano parametri dei materiali `M_GeoEntity*`. La
soglia del ritaglio, in Unreal, è una proprietà fissa del materiale (0,5),
non un parametro: la soglia del file si ottiene **spostando l'alfa**, alfa +
0,5 − soglia. Un trucco piccolo che evita un materiale per ogni soglia.

Attenzione a un default: un materiale glTF senza fattori ha metallo **1** (la
specifica dice così). Un modello che sembra troppo scuro e metallico spesso è
scritto così davvero.

### Quello che non disegniamo ancora

Gli **scheletri** (persone, animali): la mesh si deforma una volta, alla
lettura, con le ossa nella loro posa del file, e resta così. I **morph
target** (le facce che cambiano espressione): ignorati. Le texture normali e
di occlusione: ignorate (i fattori no). Le compressioni (Draco, meshopt): un
errore che dice come riesportare.

---

## 21.11 Le animazioni dei file

Un'animazione di glTF è un insieme di **canali**: ognuno muove una cosa
(traslazione, rotazione o scala) di un nodo, con una **curva**: dei tempi e
dei valori.

### Le curve

Fra due chiavi il valore si **interpola** in tre modi:

- **a gradino**: il valore resta quello della chiave prima, poi salta;
- **lineare**: in linea retta. Per le rotazioni non si può fare una media dei
  quaternioni: si usa lo **slerp** (*spherical linear interpolation*), che va
  da una rotazione all'altra a velocità costante, per la via più corta;
- **cubica** (Hermite): ogni chiave ha anche due **tangenti** (la velocità
  in entrata e in uscita), e la curva passa per i valori con quelle
  pendenze. Con le tangenti a zero è una "S" morbida.

Prima della prima chiave vale la prima, dopo l'ultima l'ultima. Il giro
(*loop*) lo decide chi fa girare l'animazione, non la curva.

### Un nodo animato è una parte

Un nodo che si muove non si può cuocere nei vertici (21.4): diventa una
**parte**, come un DOF. Anche la formula è la stessa:

```
trasformazione della parte = Prima · Posa(t) · Dopo
```

con Prima = le trasformazioni sopra il nodo, Dopo = l'inverso della
conversione degli assi, e la Posa (traslazione, quaternione, scala) **nelle
coordinate del file**, come i valori dei DOF di OpenFlight. A riposo la posa
è quella del file, e il modello è com'è stato fatto.

Anche qui gli angoli sono **matematici**: una rotazione positiva attorno
all'alto gira a **sinistra**. È così in glTF, in Blender, in OpenFlight. Un
test con un carro fatto davvero in Blender lo fissa: +90 gradi, la canna
finisce a sinistra.

### In Unreal

Ogni entità ha la sua animazione che gira (quale, da quando, a che velocità,
in loop o una volta) e la sua **posa** nello stato del rig. A ogni frame,
dopo la posizione dell'attore, si calcola la posa di adesso e si aggiornano
le parti animate. Un modello, cento entità, cento pose.

- `geo.Entities.Animation <entità>`: l'elenco delle animazioni;
- `geo.Entities.Animation <entità> <nome|numero> [loop|once] [velocità]`:
  la fa girare (velocità negativa: all'indietro);
- `stop` la ferma dov'è, `reset` torna a riposo;
- nella tabella, `anim <nome>` la fa girare sempre (un radar, un rotore),
  ogni entità in un punto diverso del giro: cento radar non girano in fase.

---

## 21.12 La conversione: `geoworld convert-models`

```bat
geoworld convert-models D:\db\Models
```

Cammina nella cartella (anche tutto il database) e converte ogni modello che
GeoWorld non legge, con lo strumento giusto:

| Da | A | Con |
|---|---|---|
| `.ive`, `.osgb`, `.osgt`, `.osg` | `.flt` | `osgconv` (OpenSceneGraph): `.flt` è l'unico formato aperto che conserva DOF, switch e LOD |
| `.fbx` | `.glb` | FBX2glTF, o Blender |
| `.dae`, `.3ds`, `.blend`, `.stl`, `.ply`... | `.glb` | Blender, in background (senza finestra), con uno script nostro |

Come `make`: un modello già convertito, più recente dell'originale, si salta.
Senza `-o` il file nuovo va **accanto** all'originale: la cartella dei
modelli resta la stessa e le texture si trovano dove erano. Uno strumento che
manca non ferma il resto: il comando elenca i file rimasti e dice come
procurarselo.

I test usano strumenti **finti** (tre script che si comportano come
`osgconv`, FBX2glTF e Blender): provano tutto quello che è nostro. Lo script
di Blender è stato provato con Blender vero.

---

## 21.13 Le articolazioni: chi muove le parti

Un DOF (21.5) dice **come** una parte si può muovere; non dice **chi** la
muove, né quando. In un IG le ragioni sono quattro:

| Chi | Esempio |
|---|---|
| un **protocollo** | la torretta di un carro che arriva da DIS, i flap di un aereo da CIGI |
| una **regola** | il rotore che gira quando il motore è acceso, le ruote che rotolano con la velocità |
| una **curva** | il carrello che scende in 8 secondi, il rinculo della canna |
| un **comando** | `geo.Entities.Articulate`, per provare a mano |

### Il descrittore

Il file del modello non sa che la sua "torretta" è il parametro 4096 di DIS.
Lo dice un **descrittore**: un JSON accanto al modello, con lo stesso nome
(`carro.glb` → `carro.geoworld.json`):

```json
{
  "articulations": [
    { "dis": 4096, "part": "torretta" },
    { "dis": 4416, "part": "canna", "motion": "pitch", "min": -8, "max": 20, "pivot": [1.0, 0.0, 1.9] }
  ],
  "procedural": [ { "part": "rotore", "type": "rotor", "rpm": 280, "when": "engine" } ],
  "curves": [ { "name": "rinculo", "part": "canna", "motion": "x", "keys": [[0, 0], [0.06, -0.45], [0.8, 0]] } ],
  "attach_points": [ { "name": "mitragliatrice", "station": 1, "part": "torretta", "position": [0.2, 0.55, 2.3] } ],
  "cables": [ { "name": "antenna", "from": { "part": "torretta", "position": [-0.9, 0.6, 2.3] },
                "to": { "part": "root", "position": [-2.9, 0.9, 1.5] }, "sag": 0.15 } ]
}
```

Le coordinate sono quelle del **rig**: avanti, destra, alto, in metri.
`geomodel_info` le stampa per ogni parte ("nella radice: avanti 1.00..5.00,
...": la canna va da 1 a 5 m davanti al centro): per scrivere un perno non
serve aprire il modellatore. Senza descrittore se ne fa uno **automatico**
dai nomi ("rotor", "elica", "ruota", "torretta", "canna"...): un aiuto per
vedere subito qualcosa che si muove, non una garanzia.

### Due convenzioni di angoli, e una sola parola

OpenFlight, glTF e Blender usano gli angoli **matematici** (21.2, trappola
3): l'imbardata positiva gira a **sinistra**. DIS, CIGI e i piloti usano la
**bussola**: l'imbardata positiva gira a **destra**, il beccheggio positivo
alza il muso, il rollio positivo abbassa l'ala destra. Tutto quello che
arriva da fuori (protocolli, comandi, descrittore) parla la lingua di DIS; il
cambio di segno verso un DOF di OpenFlight si fa in **un punto solo**
(`PoseToDof`). Un test lo fissa: DIS +90 e la canna va a destra, anche se il
DOF riceve −90.

### Le cause si sommano

Una parte può essere mossa da più ragioni insieme (un rotore che gira e un
comando che lo inclina): i contributi si **sommano** sulla sua posa (sei
numeri: tre angoli, tre spostamenti). Poi:

- se la parte è un **DOF**, la posa diventa i valori del DOF, **dentro i suoi
  limiti** (il modello sa fin dove la torretta può girare);
- se no (glTF, OBJ: non hanno DOF), il nodo che il descrittore nomina diventa
  una parte del rig (21.4: "parti solo dove servono", e questa serve) e si
  muove attorno a un **perno**.

### Il perno

Una torretta gira attorno al suo centro; una canna si alza attorno agli
**orecchioni**, il suo attacco, dietro. Di default il perno è il centro della
geometria della parte (giusto per la torretta, sbagliato per la canna); il
descrittore lo può scrivere (`"pivot"`). Il moto attorno a un perno P è:

```
sposta P nell'origine · ruota · riporta P al suo posto
```

ed agisce **dentro** la parte, prima della sua trasformazione: così si somma
a quello che la parte fa già (la madre che gira, un'animazione del file).

### DIS e CIGI

DIS manda i **parametri articolati**: un tipo e un valore. Il tipo è la
**classe** della parte (un multiplo di 32: 4096 torretta, 4416 cannone, 3072
carrello) più la **metrica** (11 azimut, 13 elevazione, 15 rotazione, 5/7/9
gli spostamenti). Il numero pari dopo una metrica è la sua **velocità**: si
integra nel tempo (gradi al secondo → gradi). CIGI manda per ogni parte (un
numero suo) sei valori. Il descrittore dice quale parte del modello risponde.

### Le regole

- **rotore**: insegue i giri voluti con una **costante di tempo** di 3 s:
  ogni secondo recupera una parte della differenza (`1 − e^(−dt/τ)`), come un
  motore vero che non scatta;
- **ruota**: gira di `velocità / raggio` radianti al secondo, con la
  velocità lungo l'avanti del corpo (in retromarcia al contrario);
- **sterzo**: la **bicicletta equivalente**: un veicolo che gira con velocità
  d'imbardata ω a velocità v, con passo L, ha le ruote davanti girate di
  `atan(L · ω / v)`.

### Curve e sequenze

Le **curve** del descrittore sono come quelle di glTF (21.11), con un valore
solo: a gradino, lineari, morbide (partono e arrivano piano). Partono con un
comando, anche all'indietro (il carrello che risale), e restano all'ultimo
valore. Le **sequenze** di OpenFlight (21.6) ora girano: il fotogramma viene
dal tempo (durata del giro, ultimo fotogramma più lungo, avanti e indietro,
numero di giri).

### I cavi: la catenaria

Un filo appeso fra due punti non fa una parabola ma una **catenaria**:
`z = a · cosh(x / a)`, con `a` = tensione orizzontale / peso al metro. Dati i
due estremi e la lunghezza (o la **freccia**, quanto scende a metà), `a` si
trova con qualche passo di **Newton** (un metodo per risolvere un'equazione
migliorando una stima). In Unreal il filo è una fila di cilindri, rifatta
quando un estremo si muove: l'antenna del carro segue la torretta.

### I carichi

Un aereo ha delle **stazioni** sotto le ali; DIS dice che cosa porta ognuna
(un tipo di entità), il descrittore dice dove sta (`attach_points`). Il
carico prende il modello dalla tabella **come un'entità di quel tipo**, e
segue il suo punto di attacco. Quando il missile parte, DIS lo toglie dalla
stazione e crea un'entità nuova che vola: lo **stacco** lo fa il protocollo.

### In Unreal

A ogni frame, dopo la posizione dell'attore: le cause → lo stato del rig →
le trasformazioni delle parti → i cavi → i carichi. I comandi:

- `geo.Entities.Dof <entità>`: in fondo, il descrittore (articolazioni,
  regole con i giri di adesso, curve, attacchi, cavi, avvisi);
- `geo.Entities.Articulate <entità> dis:4107 90`: la torretta a 90 gradi a
  destra (4096 + 11); `cigi:2 ...`, il nome di un'articolazione, o il nome di
  una parte (sei valori); `reset`;
- `geo.Entities.Curve <entità> rinculo [reverse|stop] [velocità]`;
- `geo.Entities.Store <entità> 1 2.9.105.1.1`, `none`, `reset`.

---

## 21.14 La termica: quanto è calda ogni parte

Una termocamera non vede i colori: vede quanto **irraggia** ogni superficie.
Un corpo a temperatura T irraggia `ε σ T⁴` watt per metro quadro (la legge di
**Stefan-Boltzmann**: σ = 5,67·10⁻⁸, ε l'**emissività**, quasi 1 per una
vernice, poca per il metallo lucido). Quindi per disegnare un carro all'IR
serve la temperatura di ogni sua parte.

### Nodi concentrati

Non si calcola la temperatura di ogni millimetro: un'entità ha poche
**zone** (scafo, motore, scarico, ruote), ognuna con **una** temperatura. Per
ognuna si scrive il bilancio dell'energia: quanto entra meno quanto esce fa
cambiare la temperatura, tanto più piano quanto più la zona è pesante (la
**capacità termica** C, in joule per grado):

```
C dT/dt = potenza del motore + sole assorbito
        + irraggiamento (cielo e suolo che arrivano, meno quello che parte)
        + convezione (l'aria che porta via, o porta, calore)
        + conduzione dalle altre zone
```

### Il mondo

- il **sole**: dipende dalla sua altezza (più aria da attraversare, meno
  luce: la "massa d'aria") e dalle nuvole, che tolgono la luce diretta;
- il **cielo** irraggia verso di noi come un corpo a una sua temperatura:
  con il sereno molto più freddo dell'aria (−3 gradi con 15 d'aria), con il
  coperto quasi all'aria. È per questo che di notte, con il sereno, un mezzo
  spento diventa **più freddo dell'aria**: irraggia verso un cielo freddo più
  di quanto riceve. Nelle termocamere è il "contrasto invertito";
- la **convezione** cresce con l'aria che passa (il vento, il moto): porta
  tutto verso la temperatura dell'aria. Su un aereo veloce l'aria che si
  ferma sulla pelle si scalda (la **temperatura di recupero**: +38 gradi a
  300 m/s);
- il **motore** è una potenza (decine di kilowatt per un'auto); un
  **termostato** lo tiene a 90 gradi (il radiatore porta via il resto);
  certe zone hanno una temperatura **fissa** quando sono attive (il
  pennacchio di un missile a 1500 gradi, una persona a 30).

### Eulero implicito

Per avanzare nel tempo, il modo semplice (**esplicito**) usa le temperature
di adesso per calcolare quelle fra un secondo. Ma se una zona è leggera
(lo scarico) e il passo è lungo, sbaglia di molto e può "esplodere". Il modo
**implicito** scrive il bilancio con le temperature **di dopo**, e risolve
un piccolo sistema (una riga per zona): è stabile con qualsiasi passo. Con un
passo infinito dà la temperatura a cui la zona arriverebbe aspettando per
sempre: lo **stato stazionario**. Un'entità appena apparsa parte da lì.

Il T⁴ non è lineare: si approssima con la sua tangente attorno alla stima
(`T⁴ ≈ 4T₀³ T − 3T₀⁴`) e si ripete un paio di volte: il metodo di **Newton**.

### Le zone e le parti

Le zone vengono dal descrittore (`"thermal"`: capacità, area, emissività,
assorbimento del sole, potenza, termostato, quali parti) o, senza, sono
quelle **di serie** del dominio (un'auto, un aereo, una nave, una persona),
scalate con la grandezza del modello. Ogni parte del rig va nella zona che la
nomina o la riconosce dal nome ("engine", "motore", "wheel"...), se no in
quella della madre.

### In Unreal

La termica gira per tutte le entità (anche fuori vista: un motore si scalda
anche se non lo guardiamo), un passo al secondo, con il meteo (l'aria alla
quota dell'entità, il vento, le nuvole, la pioggia) e il cielo (il sole). I
comandi:

- `geo.Entities.Thermal [entità] [soak]`: il mondo, o le zone di un'entità
  con le temperature; `soak` la porta a regime;
- `geo.Entities.ThermalView 1 [min max]`: i **falsi colori**, dal nero (freddo)
  al bianco (caldo) passando per viola, rosso, arancio, giallo;
- `geo.Entities.ThermalSpeed 60`: un minuto al secondo;
- `geo.Entities.Engine <entità> on|off|auto`.

Per i sensori (dopo): `GetEntityThermal` dà temperatura ed emissività di
ogni zona; il sensore le trasformerà in radianza nella sua banda (Planck),
con l'atmosfera e il rumore.

---

## 21.15 Collisioni e interrogazioni

In un simulatore distribuito chi muove le entità è l'**host** (DIS, CIGI):
l'IG le disegna dove gli dicono. Ma l'IG è quello che vede la scena tutta
insieme: gli si chiede di **accorgersi** (due mezzi che si toccano, un aereo
nel terreno) e di **rispondere** a delle domande: quanto è alto il terreno
qui (**HOT**, *Height Of Terrain*), quanto è alto quell'aereo sopra il
terreno (**HAT**, *Height Above Terrain*), che cosa colpisce questo
segmento (la **linea di vista**: due cose si vedono se il segmento fra loro
non colpisce niente).

### Le forme

Le collisioni non si fanno con i triangoli (troppi): ogni parte ha una o più
forme semplici, **scatole** orientate e **capsule** (un segmento con un
raggio: una canna, un palo; lunga zero è una sfera). Stanno nel sistema
della loro parte, quindi la seguono quando si muove. Vengono dal
descrittore (`"collision"`) o da sole (la scatola della geometria di ogni
parte).

### Gli assi separatori

Come si sa se due scatole girate si toccano? Il **teorema degli assi
separatori**: due forme convesse non si toccano se e solo se esiste una retta
su cui le loro "ombre" (le proiezioni) non si sovrappongono. Per due scatole
basta provare 15 rette: le 3 direzioni delle facce di ognuna e i 9 prodotti
vettoriali fra i loro spigoli. Se su tutte le ombre si sovrappongono, si
toccano; la retta con la sovrapposizione più piccola dà la direzione del
contatto (la **normale**) e quanto si compenetrano.

Per le capsule si cercano i **punti più vicini** fra i loro segmenti: se sono
più vicini della somma dei raggi, si toccano.

### Prima chi è vicino a chi

Provare tutte le coppie di 400 entità sono 80 000 test per frame. Prima si
mette ogni entità in una **griglia** di celle (50 m) con la sfera che la
contiene: solo chi sta nella stessa cella, con le sfere che si toccano, passa
ai test veri. È lo stesso "prima grossolano, poi preciso" del quadtree del
terreno (capitolo 5).

### Il terreno

Un segmento contro il terreno si percorre a passi: a ogni passo si guarda se
il punto è sopra o sotto il suolo; appena passa sotto, la **bisezione** (si
dimezza l'intervallo finché è piccolissimo) trova il punto. La normale del
terreno viene dalle quote attorno (a nord, sud, est, ovest). Il terreno è
quello **disegnato**: quello su cui stanno le auto e gli alberi.

### Gli eventi

Un urto si dice quando **comincia**: chi, contro chi, dove, la velocità
lungo la normale e l'energia, `½ μ v²` con la "massa ridotta"
`μ = m₁ m₂ / (m₁ + m₂)` (contro il terreno, la massa del mezzo). Va nel
registro, ai Blueprint (`OnEntityCollision`) e, poi, al danno.

### I comandi

- `geo.Entities.Shapes 1`: disegna le forme; `geo.Entities.Shapes <entità>` le
  elenca;
- `geo.Entities.Collisions [on|off]`: le ultime collisioni;
- `geo.Entities.HOT [lat lon]`, `geo.Entities.HAT <entità>`;
- `geo.Entities.LOS <da> <a>`: si vedono, o che cosa c'è in mezzo.

---

## 21.16 Il danno

Il danno arriva da due parti: il **protocollo** (DIS lo scrive nei bit di
aspetto di ogni entità: nessuno, leggero, medio, distrutto, e se fuma o
brucia) e i **nostri eventi** (gli urti del capitolo prima). Si vede il
peggiore dei due.

### La salute

Ogni parte ha una **salute** da 1 (integra) a 0 (distrutta). Un urto di
energia E su una parte le toglie E/T, dove T è la sua **robustezza** (quanti
joule servono per distruggerla: dal descrittore, o 50 joule per chilo di
massa). Il livello dell'entità viene dalla salute: lo scafo conta di più, una
parte persa fa almeno "medio". Il danno sale soltanto: un mezzo non si ripara
da solo.

### Come si vede

1. lo **switch del danno**, se il modello lo ha (21.6): la versione intatta e
   quella distrutta, una maschera per livello;
2. il materiale che si **annerisce**: copie dei materiali solo per quell'entità,
   con la tinta sempre più scura;
3. il **fumo** dal livello medio e il **fuoco** quando è distrutto, per qualche
   minuto;
4. le parti che **volano via** (la torretta di un carro): diventano detriti che
   cadono, rimbalzano e si fermano.

### Gli sbuffi

Fumo e fuoco sono **sbuffi**: un emettitore ne fa nascere un certo numero al
secondo; ognuno vive qualche secondo, sale (il fumo è caldo), si allarga,
segue sempre di più il vento e diventa trasparente. Ognuno è una sfera
traslucida con i bordi sfumati (il materiale `M_GeoEffect`: dove la sfera è
vista di taglio l'opacità va a zero, con la **Fresnel**, e sembra una
nuvoletta). Per una colonna di fumo vista da lontano bastano una ventina di
sbuffi grandi.

### I detriti

Un detrito è un sasso: la **gravità** lo tira giù, quando tocca il terreno
**rimbalza** (la velocità verticale si gira e diventa un terzo: la
*restituzione*) e scivola perdendo velocità (l'*attrito*), finché si ferma.
Intanto gira su se stesso: per tenere i suoi assi dritti si ruotano con la
formula di **Rodrigues** (la rotazione di un vettore attorno a un asse).

### Il calore

Un incendio scalda la lamiera: nella termica (21.14) ogni zona riceve una
potenza per metro quadro. Un'auto che brucia dieci minuti arriva a
centinaia di gradi e resta calda per ore: è quello che una termocamera vede.

`geo.Entities.Damage <entità>` dice lo stato; `0`..`3` dà un livello,
`reset` ripara, `hit <parte> <kJ>` dà un colpo.

---

## 21.17 Luci, visibilità, assetto, effetti del moto

### Le luci

Di notte, senza luci, un aereo è invisibile. Le regole dicono quali luci ha
ognuno: un aereo la **rossa a sinistra**, la verde a destra, la bianca in coda
(così chi lo vede capisce da che parte va), l'**anticollisione** rossa che
lampeggia, i flash bianchi, i fari di atterraggio; un'auto i fari e le luci
rosse; una nave la luce di testa d'albero e quelle di via. Le accende il
protocollo (DIS lo scrive nei bit di aspetto) o, se tace, la notte.

Una luce lontana è un punto. Si disegna come una sfera luminosa con una
**dimensione minima in pixel**: il diametro che a quella distanza fa 2,5
pixel (`2 d tan(fov/2) × pixel / righe`). Solo i fari vicini illuminano
davvero (luci di Unreal: costano, al più dodici).

### Da lontano

Lo stesso conto dice quanti pixel occupa il modello: sotto i 3 si disegna un
puntino del colore della fazione, così un aereo a 20 km non sparisce.

### L'assetto

Un'auto appoggiata al terreno ne prende la quota; per prenderne anche la
**pendenza** servono più punti: la quota del suolo sotto le quattro "ruote".
Il piano che passa meglio per quattro punti (i **minimi quadrati**: il piano
che rende più piccola la somma dei quadrati degli scarti) dà la quota del
centro, il **beccheggio** (davanti più alto: muso su) e il **rollio** (destra
più alta: inclinato a sinistra). Lo stesso con le **onde** per le navi: il
materiale dell'acqua disegna onde di Gerstner, e la stessa formula dice
quanto è alta l'acqua sotto la prua, la poppa e i fianchi.

### Gli effetti del moto

Gli sbuffi del danno, con altri numeri: lo **scarico** dei motori, la
**polvere** dietro chi corre sul terreno asciutto, la **scia di
condensazione** degli aerei nell'aria sotto i −40 gradi (il vapore dei gas di
scarico gela: il criterio di Schmidt-Appleman), la scia bianca delle navi.

I comandi: `geo.Entities.Lights [entità|0|1]`, `geo.Entities.Attitude 0|1`,
`geo.Entities.MotionEffects 0|1`.

---

## 21.18 Che cosa manca

I modelli sono finiti (da M1 a M7). Restano i protocolli: CIGI e DIS
(che useranno le articolazioni, i componenti, il danno, le richieste di
quota e di linea di vista di questo capitolo), poi HLA; e le viste
multiple.

---

## Riassunto

- Due rappresentazioni: **`FModel`** fedele al file, **`FModelRig`** pronto da
  disegnare. Le conversioni stanno in **un punto solo**, `BuildRig`.
- Le trappole: la **mano** (riflessione, triangoli da girare), l'**avanti** non
  garantito (le correzioni della regola), gli **angoli** matematici che
  girano a sinistra (OpenFlight, glTF, Blender), le **unità**, le **UV**
  (girate per OpenFlight e OBJ, non per glTF), i **colori lineari** di glTF.
- OpenFlight è una sequenza di record con **Push/Pop** e **palette**; glTF è
  un JSON che dice dove sono i numeri (buffer, fette, accessor).
- Il rig tiene **parti solo dove servono**: radice, DOF, nodi animati,
  switch, LOD, sequenze. Il resto si cuoce nei vertici.
- Un DOF è **Prima · Moto · Dopo**, un nodo animato **Prima · Posa · Dopo**:
  a riposo il modello è com'è stato fatto.
- Le curve: a gradino, lineari (slerp per le rotazioni), cubiche di Hermite.
- Le texture si **cercano** (il percorso del file è di un'altra macchina), o
  sono **dentro** il file (glTF); SGI la decodifichiamo noi.
- In Unreal: il file su un **thread di lavoro**, gli oggetti sul **game
  thread**, un modello per frame; un modello per tutti, uno **stato del rig**
  (DOF, pose, switch) per entità.
- I formati chiusi si **convertono** una volta, con gli strumenti di chi li
  ha fatti.
- Il **descrittore** (`<modello>.geoworld.json`) dice chi muove le parti:
  DIS (classe + metrica), CIGI, regole (rotori, ruote, sterzo), curve,
  sequenze, stazioni, cavi. Senza, uno automatico dai nomi.
- Da fuori si parla **DIS** (imbardata a destra); verso OpenFlight il segno si
  cambia in un punto solo. Le cause si **sommano**; un DOF tiene i suoi
  limiti, un nodo qualsiasi si muove attorno al suo **perno**.
- I cavi sono **catenarie**; i carichi seguono la loro stazione, e li stacca il
  protocollo.
- La **termica**: poche zone a temperatura unica (nodi concentrati), il
  bilancio di sole, cielo, aria, motore e conduzione, **Eulero implicito**
  (stabile con ogni passo; il passo infinito è lo stato stazionario), il
  termostato e le zone fisse. Di notte con il sereno un mezzo spento è più
  freddo dell'aria. I **falsi colori** per vederla.
- Le **collisioni**: scatole e capsule per parte che seguono le parti; gli
  **assi separatori**; prima la **griglia**, poi i test veri; gli eventi
  detti una volta, con l'energia. Le **interrogazioni**: HOT, HAT, la linea di
  vista contro il terreno disegnato e le entità.
- Il **danno**: il peggiore fra protocollo e urti; la salute per parte, la
  robustezza; lo switch, l'annerito, gli **sbuffi** di fumo e fuoco, i
  **detriti** che rimbalzano; il calore dell'incendio nella termica.
- Le **luci** (navigazione, anticollisione, fari, punti luce) con la
  **dimensione minima in pixel**; il puntino da lontano; l'**assetto** dai
  minimi quadrati di quattro punti (terreno, onde); scarico, polvere, scie.
