# DIS — GeoWorld in una rete DIS: decisioni e motivazioni

> Il racconto per chi impara è in `docs/manuale/23-dis.md`; come provarlo in
> `docs/dis-verifica.md`. Le basi (lo stato canonico, le trappole, i nove
> algoritmi, l'ora di DIS, il registro) sono in `docs/fase7-design.md`.

## 1. Che cosa fa

DIS (IEEE 1278.1) non ha un capo. Ogni simulatore manda in broadcast o
multicast lo stato delle **sue** entità e tutti ascoltano tutti. GeoWorld:

- **ascolta**: le Entity State (e le Entity State Update di DIS 7) diventano
  entità del registro, come quelle della memoria condivisa e di CIGI; Fire e
  Detonation diventano eventi;
- **pubblica** (se glielo si chiede): la camera del Play diventa un'entità
  DIS, mandata solo quando chi ascolta sbaglierebbe troppo.

| PDU | Che cosa ne facciamo |
|---|---|
| 1 Entity State | l'entità: tipo, nome, fazione, ECEF, angoli, estrapolazione, aspetto, parti, carichi |
| 67 Entity State Update (DIS 7) | lo stato di un'entità che conosciamo già (senza tipo, nome, estrapolazione) |
| 2 Fire | un evento: chi spara, a chi, dove, che munizione, la velocità, la gittata |
| 3 Detonation | un evento: dove, chi, che munizione, l'esito |
| le altre | contate e saltate |

Versioni 4-7 (le PDU di stato sono uguali dal 1995). Una sola esercitazione
(o tutte, con 0).

## 2. Dove sta

| File | Strato | Contenuto |
|---|---|---|
| `GeoEntities/Public/Entities/Bytes.h` | puro | leggere e scrivere i numeri nei due ordini (da CIGI, ora comune) |
| `GeoEntities/Public/Dis/DisPdu.h` | puro | le PDU (big-endian), i parametri variabili, il timestamp, i testi (tipo, id) |
| `GeoEntities/Public/Dis/DisTranslator.h` | puro | PDU → forma canonica: l'aspetto, le parti, l'accelerazione nel mondo, l'orologio di ogni simulatore, il battito e i 12 s, gli eventi |
| `GeoEntities/Public/Dis/DisPublisher.h` | puro | pubblicare: la velocità dalla camera, quando mandare (soglie e battito), la PDU |
| `GeoEntities/Public/Entities/EntityFrames.h` | puro | `OrientationFromActorAxes`: dagli assi di una camera di Unreal all'orientamento canonico |
| `GeoEntities/Private/Sources/GeoDisSource.h/.cpp` | Unreal | il socket (broadcast, multicast), il thread |
| `GeoEntities/Public/GeoDisSubsystem.h`, `Private/GeoDisSubsystem.cpp` | Unreal | eventi (delegati, segni a schermo), pubblicazione della camera, diagnostica |
| `Pipeline/geoworld/dis.py` | Python | una rete finta (`geoworld demo-dis`), la terza scrittura delle PDU |
| `Tools/StandaloneTests/make_dis_fixture.py` | Python | le PDU di prova scritte da **open-dis** |
| `Tools/StandaloneTests/geodis_main.cpp` | test | 41 controlli |

## 3. I byte, e tre scritture

Tutto big-endian. Intestazione di 12 byte (versione, esercitazione, tipo,
famiglia, timestamp, lunghezza, stato in DIS 7); Entity State 144 byte + 16
per parametro variabile; Fire 96; Detonation 104 + 16 per parametro.

Le PDU di prova sono scritte da **open-dis** (un'implementazione di DIS in
Python, da PyPI, che non abbiamo scritto noi), dal nostro C++ e dal nostro
Python: **gli stessi 344 byte**. open-dis scrive i parametri variabili in modo
generico e non si presta a scrivere una parte articolata: quelli i test li
controllano con i byte scritti a mano dallo standard (`0 | cambi | attaccata a
| classe+metrica | valore float | imbottitura`).

Una PDU è **rotta** se è corta, se la lunghezza dell'intestazione non torna
con il datagramma, se i parametri escono, se la versione non è 4-7. Un tipo
che non leggiamo è valido (si conta).

## 4. Dalla PDU all'entità

**La chiave**: (numero della sorgente DIS, sito:applicazione:entità in 48
bit). **Posizione e velocità** sono già ECEF; **l'orientamento** sono gli
angoli ψ, θ, φ rispetto agli assi ECEF: `OrientationFromDisEuler`, la
trappola 2. Le quote sono ellissoidiche: niente geoide.

**L'estrapolazione**: l'algoritmo ha gli stessi numeri di `EDeadReckoning`.
L'accelerazione canonica è nel **mondo**; per gli algoritmi negli assi del
corpo (FPB, RPB, RVB, FVB) DIS la manda nel corpo, e si riporta nel mondo con
il teorema del trasporto: **a = R (ab + ω × vb)**. È il contrario di quello
che fa `Extrapolate`, e il test lo prova con una virata stabile (ab = 0, il
mondo vede la centripeta, mezzo giro dopo l'entità è a un diametro).

**L'aspetto** (32 bit): danno (bit 3-4), fumo (5-6), fiamme (15), fermo (20),
motore (21), disattivata (22: se ne va). I bit 12-14 sono luci diverse per
dominio: terra fari/posteriori/stop, aria atterraggio/navigazione/
anticollisione, mare luci di via (13). Le luci di DIS sono sempre "del
protocollo" (`bLightsKnown`).

**I parametri variabili**: le **parti articolate** (classe multiplo di 32 +
metrica) diventano `FArticulationValue` con sorgente DIS — gli **angoli sono in
radianti** (si portano in gradi, la convenzione di `Articulation.h`) e la **z è
in giù** (si gira); le **parti agganciate** diventano carichi sulle stazioni
(quelle staccate o vuote no). DIS manda la lista intera ogni volta: sostituisce
quella di prima (`bArticulationsComplete`, `bHasStores`).

**Appoggio al terreno**: i veicoli di terra e le persone si appoggiano al
**nostro** terreno (il loro simulatore ne ha un altro, e senza si vedrebbero
sospesi o sepolti); `geo.Dis.Clamp 0` per lasciarli dove dicono.

**Entity State Update**: solo per chi conosciamo già (senza tipo non si sa
che cosa disegnare); tipo, nome, fazione e algoritmo restano quelli dell'ultima
Entity State.

## 5. Il tempo

Ogni simulatore (sito:applicazione) ha il **suo** orologio, e il suo
timestamp riparte ogni ora. Per ognuno: `FHourUnwrapper` (l'ora che scocca) e
`FClockSync` (lo scarto con il nostro orologio, il minimo dei ritardi). Il
tempo dello stato si porta nel **nostro** orologio: per il registro tutte le
entità DIS hanno un tempo solo, anche da simulatori con orologi diversissimi
(il test: due simulatori con 2000 s di differenza, mezzo secondo resta mezzo
secondo). Per chi manda timestamp sbagliati: `geo.Dis.Timestamps 0` (vale
l'arrivo).

## 6. Il battito e chi se ne va

Un simulatore DIS rimanda le entità ferme ogni 5 s; un'entità **se ne va dopo
12 s di silenzio** (2,4 battiti, lo standard) o con l'aspetto "disattivata". Il
registro toglie chi tace da 5 s: il traduttore gli manda **un battito vuoto al
secondo** per chi è vivo, e il "rimuovi" dopo 12 s. Il traduttore lo chiama il
thread anche quando non arrivano PDU (ogni 0,1 s).

## 7. Gli eventi

Fire e Detonation diventano `FFireEvent` e `FDetonationEvent` (chi, a chi,
dove, la munizione, l'esito). In Unreal: i delegati **`OnFire`** e
**`OnDetonation`** per i Blueprint (un suono, un effetto, una camera che
trema), una riga gialla (lo sparo) e una sfera arancione di 15 m (la
detonazione) per 3 s, l'elenco in `geo.Dis.Events`. Il **danno** no: in DIS lo
decide il simulatore del bersaglio, che lo manda nell'aspetto.

## 8. Pubblicare

`geo.Dis.Publish 1`: la camera del Play diventa un'entità (di serie
1:3001:1, tipo 1.2.105.1, "GEOWORLD"). In DIS non si manda lo stato a ogni
frame: si fa la **stessa estrapolazione** di chi ascolta (dall'ultimo stato
mandato) e si manda quando la verità se ne allontana più di **1 m o 3 gradi**,
o ogni **5 s** (il battito), o quando cambia l'aspetto. Dritti a 100 m/s: 5
PDU in 20 s. In virata a 6°/s con FPW: 45 PDU, e l'errore di chi ascolta non
supera mai 1 m; con RVB (che conosce la rotazione): 5.

**La velocità della camera**: la camera ha solo posizioni, frame dopo frame.
`FMotionEstimator` le deriva (un filtro esponenziale di 0,15 s), con le
velocità angolari del corpo dalla rotazione fra due pose (q⁻¹ q').
**L'orientamento della camera**: dagli assi della camera nello spazio di Unreal
all'orientamento canonico (`OrientationFromActorAxes`, il contrario di
`ActorAxesInUnreal`; provato su 500 orientamenti con l'origine a Roma). **Il
timestamp** è assoluto: i secondi dentro l'ora UTC.

Le nostre PDU tornano anche a noi (il broadcast): il traduttore salta il
nostro sito:applicazione.

## 9. La rete

Un socket UDP solo, con il riuso dell'indirizzo (altri programmi DIS sulla
stessa macchina) e il broadcast; con un indirizzo multicast (224-239.x.x.x) ci
si unisce al gruppo. Si ascolta sulla porta (3000 di serie); si pubblica
all'indirizzo (il broadcast di serie). Sulla stessa macchina, per provare:
`geoworld demo-dis --to 127.0.0.1`.

## 10. Che cosa manca

- le PDU di gestione della simulazione (Start/Resume, Stop/Freeze,
  Create/Remove Entity, Acknowledge), Collision, Signal/Transmitter (la radio),
  Electromagnetic Emission (i radar), Designator, IFF;
- il **danno** dalle detonazioni (lo manda il bersaglio, ed è giusto così) e
  un vero effetto di esplosione (oggi un segno di debug e il delegato);
- la gerarchia delle parti articolate ("attaccata a"): ogni parte si muove
  rispetto all'entità;
- i **tipi delle entità per paese/categoria** nella tabella dei modelli ci
  sono (Fase 7); manca la tabella delle munizioni;
- l'**HLA** (prossimo): l'RPR-FOM è DIS sopra un RTI;
- la prova con una rete DIS **vera** (un VR-Forces, un MÄK, un JSAF): non c'è
  stata qui. open-dis è un controllo indipendente dei byte, non di un
  simulatore.
