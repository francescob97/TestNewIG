# CIGI — GeoWorld come generatore di immagini: decisioni e motivazioni

> Il racconto per chi impara è in `docs/manuale/22-cigi.md`; come provarlo in
> `docs/cigi-verifica.md`. Le basi (lo stato canonico, le trappole degli
> angoli, l'estrapolazione, il registro) sono in `docs/fase7-design.md`.

## 1. Che cosa fa

CIGI 3.3 (SISO-STD-013) è il protocollo con cui un simulatore — l'**host** —
comanda un generatore di immagini — l'**IG**, noi. A ogni frame l'host manda un
messaggio UDP (porta 8004 per convenzione): `IG Control` per primo, poi le
entità, le articolazioni, il cielo, il meteo, le viste, le domande. L'IG
risponde (porta 8005) con un messaggio che comincia con `Start of Frame` e porta
le risposte.

| Pacchetto (host → IG) | Che cosa ne facciamo |
|---|---|
| 1 IG Control | il frame e il tempo dell'host, il modo (standby/operate/debug/offline), il database, l'estrapolazione permessa |
| 2 Entity Control | crea, sposta, nasconde, distrugge; il tipo è il modello (`cigi N` nella tabella); aggancio a una madre; appoggio al terreno |
| 3 Conformal Clamped Entity | la posizione al suolo e la rotta di un'entità che c'è già |
| 4, 5 Component Control (lungo e corto) | classe 0 (entità): danno, motore, luci, fumo, fiamme, fermo (sezione 6) |
| 6, 7 Articulated Part (lungo e corto) | le parti del modello (`"cigi": N` nel descrittore), sei assi |
| 8 Rate Control | l'entità (o una parte) si muove da sola con quelle velocità |
| 9 Celestial Sphere | l'ora e la data del cielo, le stelle |
| 10 Atmosphere Control | vento, temperatura, visibilità (foschia) |
| 12 Weather Control (globale) | nuvole, pioggia, neve, nevischio, grandine, fulmini, nebbia al suolo |
| 16 View Control, 21 View Definition | la vista: a quale entità è attaccata, spostamento, angoli, campo visivo |
| 22 Collision Segment Definition | segmenti attaccati a un'entità: se toccano qualcosa, lo si dice |
| 24 HAT/HOT Request | la quota sul terreno e la quota del terreno, una volta o periodica |
| 25, 26 LOS Segment / Vector Request | linee di vista fra due punti o lungo una direzione |

| Pacchetto (IG → host) | Quando |
|---|---|
| 101 Start of Frame | a ogni frame nostro, finché l'host scrive (2 s di silenzio: si smette) |
| 102, 103 HAT/HOT Response (semplice, estesa) | per ogni domanda (estesa: HAT, HOT, materiale, normale) |
| 104, 105 LOS Response (semplice, estesa) | per ogni domanda (estesa: il punto colpito, la normale) |
| 113 Collision Segment Notification | per ogni segmento che tocca terreno o un'entità |

Il resto (sezione 10) si salta con la sua lunghezza e, se conta, si dice una
volta in `geo.Cigi.Status`.

## 2. Dove sta, e chi fa cosa

```
 thread "GeoEntities CIGI 8004"              game thread
 ───────────────────────────────            ─────────────────────────────────────────
 FSocket.RecvFrom ─▶ ParseMessage           UGeoEntitySubsystem: il registro, gli attori,
                     FTranslator.Process        la camera attaccata (stesso frame dell'attore)
                        │  entità  ──── coda MPSC (quella di tutte le sorgenti) ─▶
                        │  il resto ─── coda SPSC (FGeoCigiLink.Frames) ─▶ UGeoCigiSubsystem:
                                                                ambiente → cielo, meteo
                                                                vista → AttachCamera
                                                                domande → risposte → SendTo
```

| File | Strato | Contenuto |
|---|---|---|
| `GeoEntities/Public/Cigi/CigiPackets.h` | puro | i pacchetti di CIGI 3.3: lettura (l'ordine dei byte dal numero magico) e scrittura, nei due ordini |
| `GeoEntities/Public/Cigi/CigiTranslator.h` | puro | il traduttore con la memoria di quello che l'host ha detto; il riassunto del meteo; le viste; le risposte con un `FWorld` di quattro funzioni |
| `GeoEntities/Private/Sources/GeoCigiSource.h/.cpp` | Unreal | il socket UDP condiviso (`FGeoCigiLink`), la sorgente con il suo thread |
| `GeoEntities/Public/GeoCigiSubsystem.h`, `Private/GeoCigiSubsystem.cpp` | Unreal | ambiente, camera, risposte, diagnostica |
| `GeoEntities/Private/GeoEntitiesModule.cpp` | Unreal | `geo.Cigi.*`, la riga "CIGI" nel riquadro |
| `GeoRender/.../GeoWeatherSubsystem` | Unreal | due manopole nuove: `SetHazeVisibility`, `SetGroundFog` |
| `Pipeline/geoworld/cigi.py` | Python | un host finto (`geoworld demo-cigi`), una seconda scrittura dei pacchetti, il messaggio di prova |
| `Tools/StandaloneTests/geocigi_main.cpp` | test | 89 controlli, compreso il confronto byte per byte con Python |

**Perché il traduttore gira sul thread e non sul game thread.** Il traduttore
ha uno stato (le entità che conosce, le rate, le domande periodiche) che
cambia a ogni messaggio: un solo proprietario, nessun lucchetto. Il game thread
riceve solo cose fatte: aggiornamenti canonici (come dalla memoria condivisa) e
un `FGeoCigiFrame` per messaggio.

**Perché le risposte sul game thread.** Servono il terreno disegnato e le pose
delle entità a schermo, che vivono lì.

## 3. I byte

**L'ordine dei byte è quello di chi manda.** `IG Control` (e `Start of
Frame`) porta 0x8000 nei byte 6-7: `80 00` è big-endian, `00 80` little-endian.
Si legge byte per byte, quindi va bene su qualsiasi macchina. **Si risponde
nell'ordine dell'host**: la ICD chiede a chi riceve di capirli tutti e due, ma
non tutti gli host lo fanno.

**Un pacchetto sconosciuto si salta con la sua lunghezza** (byte 1): un host
che manda pacchetti di una versione minore più nuova, o suoi, non ci rompe il
messaggio. Un messaggio è **rotto** (e si scarta tutto) se un pacchetto ha
lunghezza zero o esce dal messaggio, se il numero magico non c'è, se la
versione maggiore non è 3.

**I campi a bit**: il bit 0 è il meno significativo del byte. I test scrivono
i byte a mano per i casi in cui è facile sbagliare (il byte 4 di Entity Control
con stato, collisione e aggancio al suolo; i due DOF a 3 bit di Short
Articulated Part; tipo di nube a 4 bit e gravità a 3 bit di Weather Control).

**Due scritture indipendenti.** Il C++ e il Python (`struct`, con le tabelle
della ICD) scrivono lo stesso messaggio di prova: escono gli stessi 472 byte.
Un errore di offset dovrebbe essere nello stesso punto in tutte e due:
possibile, ma molto meno probabile. **La prova vera resta un host vero.**

## 4. Le entità

**La posizione è sul MARE**: `FEntityUpdate::bAboveSeaLevel`, e la alza il
registro con il geoide (il dataset dell'acqua, o i 48 m dell'Italia di
ripiego), come la memoria condivisa. **Gli angoli sono locali** (rispetto al NED
del punto): `OrientationFromLocalEuler`, la trappola 2 di `fase7-design.md`.

**La chiave** è (numero della sorgente CIGI, id dell'entità). Il **tipo** va in
`ModelId`: la tabella dei modelli ha già le righe `cigi N`.

**CIGI non ripete le cose.** Un'entità resta dov'è finché l'host non la
sposta; un'articolazione resta com'è; il meteo resta quello. Il registro invece
toglie chi tace da più di 5 s (il battito di DIS). Il traduttore manda quindi
**un battito vuoto** (un aggiornamento senza stato) ogni secondo per ogni
entità attiva. Se l'host sparisce del tutto, i battiti smettono e le entità se
ne vanno da sole; dopo 10 s di silenzio il thread dimentica la sessione.

**Il moto fra un messaggio e l'altro.** CIGI non estrapola, salvo che lo si
permetta. Tre casi:

1. **Rate Control** (dell'entità): l'IG la muove da sola. Le rate diventano
   velocità in ECEF e velocità angolari del corpo, e l'algoritmo è FPW (RPW se
   gira): il registro estrapola, che è proprio quello che CIGI chiede. Le rate
   negli assi del mondo (nord, est, giù) sono derivate degli angoli di Eulero:
   si convertono in velocità del corpo (p, q, r) con la formula esatta. Rate
   nuove senza un Entity Control: si riparte da dove l'entità era arrivata.
2. **Estrapolazione permessa** (il bit di IG Control **e** quello dell'Entity
   Control, come vuole la ICD): la velocità è la differenza fra le ultime due
   posizioni (fra 1 ms e 0,5 s), algoritmo FPW: fluida anche se l'IG va a 120
   Hz e l'host a 60. **Se l'host tace su di lei per più di 0,1 s, si ferma
   dove l'aveva messa** (chi non riceve comandi sta fermo): senza questo, un
   aereo fermato dall'host continuerebbe a volare con l'ultima velocità.
3. **Altrimenti**: dove dice l'host, e basta (algoritmo fermo).

**Il tempo**: il timestamp di IG Control (unità di 10 µs, valido se il suo
bit lo dice) è il tempo della simulazione; gira a 2³² (ogni 11,9 ore) e si
srotola. Senza timestamp, il tempo nostro di arrivo.

**Gli stati**: inattiva (0) = non si disegna ma l'host la ricorda (la si toglie
dal registro, e rinasce con le sue articolazioni e il suo aspetto quando torna
attiva); distrutta (2) = se ne va, **con le figlie agganciate** (la ICD).
Una madre solo inattiva non distrugge le figlie.

**L'aggancio**: Entity Control con Attach State e Parent ID. Lat/lon/alt sono
allora lo spostamento in metri negli assi della madre (avanti, destra, giù), e
gli angoli sono rispetto al corpo della madre: è esattamente `FAttachment` del
registro (pensato apposta in M3). Le rate di un'entità agganciata si ignorano
(si muove con la madre; detto in Status).

**Standby e offline** (modi 0 e 3): l'IG ignora tutto tranne IG Control;
entrarci toglie tutte le entità (il "reset" di CIGI).

**L'appoggio al terreno** (clamp 1 e 2, e Conformal Clamped Entity): diventa
`bClampToGround`; l'assetto sul terreno c'è già da M7 (quattro punti).

## 5. Le articolazioni

`Articulated Part Control` e la versione corta diventano `FArticulationValue`
con sorgente CIGI e l'id della parte: il descrittore le lega alle parti con
`"cigi": N` (M3). **La z di CIGI è in giù, la nostra in su** (la convenzione di
`Articulation.h`): si cambia segno qui, in un punto solo.

**Le rate delle parti le integra il traduttore** e manda valori assoluti. Il
motivo: `RigDrive` somma le velocità in un suo totale che un valore assoluto
nuovo non azzera; in CIGI invece un Articulated Part riporta la parte a quel
valore, e le rate ripartono da lì. Integrandole qui, il rig vede solo
posizioni, e la semantica è quella giusta. (Il prezzo: le parti con le rate si
aggiornano al ritmo dei messaggi dell'host, di solito 60 Hz.)

La parte spenta (Part Enable 0) vorrebbe dire "nascondila": non lo sappiamo
fare (la parte resta), e lo si dice una volta.

## 6. I componenti

CIGI lascia all'IG il significato dei componenti: questi sono i nostri (classe
0 = entità, istanza = id dell'entità, il valore nello **stato** del componente,
byte 7):

| Componente | Stato |
|---|---|
| 0 danno | 0 nessuno, 1 leggero, 2 medio, 3 distrutto |
| 1 motore | 0 spento, 1 acceso |
| 2 luci | un bit per luce: 0 navigazione, 1 anticollisione, 2 atterraggio, 3 fari, 4 posteriori, 5 stop |
| 3 fumo, 4 fiamme | 0 / 1 |
| 5 fermo | 1: niente estrapolazione, niente rotori |

**Le luci sono "del protocollo" solo dopo il componente 2.** Prima, le accende
la notte (M7), anche se l'host ha già mandato il danno o il motore: per questo
`FEntityAppearance` ha `bLightsKnown` (DIS: sempre vero).

## 7. L'ambiente

Gli host rimandano cielo, atmosfera e meteo a ogni frame: il traduttore dice
**quando cambiano davvero** (confronto campo per campo), e solo allora il
subsystem tocca cielo e meteo.

**Celestial Sphere**: ora e minuti (e la data MMDDYYYY se valida). L'ora è
**UTC** per la ICD 3.3; alcuni host mandano quella locale:
`geo.Cigi.LocalTime 1`. Senza data: la stessa giornata del nostro cielo.
L'intensità delle stelle (%) scala la loro luminosità; stelle spente: zero.
Il cielo, fra un minuto e l'altro, va avanti col suo orologio.

**Atmosphere**: vento (velocità e direzione da cui soffia) → `SetWind`;
temperatura → `SetTemperature` con 6,5 °C/km; **visibilità** → una foschia
nuova del meteo (`SetHazeVisibility`), la cui estinzione (3,912 / visibilità)
si somma a quella della precipitazione; oltre 50 km l'aria è limpida.

**Weather Control**, solo **globale** (regionale e di entità: ignorati, detto
in Status). Gli strati si **riassumono**, perché il nostro meteo ha un solo
strato di nubi e una precipitazione:

* le nuvole: dello strato acceso (1-3) che **copre di più** (a parità, il più
  basso) → `SetClouds(copertura, base, spessore)`;
* la precipitazione: dello strato acceso (4 pioggia, 5 neve, 6 nevischio, 7
  grandine) **più forte**; la gravità 0-5 diventa 1; 2,5; 5; 10; 25; 50 mm/h;
  una copertura 0 con lo strato acceso vuol dire "non detta": dappertutto;
* la nebbia al suolo (strato 0): visibilità e altezza (base + spessore) →
  `SetGroundFog`, che conta solo con la camera dentro;
* i fulmini: il bit Random Lightning di uno strato acceso → attività 1;
* sabbia e polvere (8, 9): non disegnate.

Quando CIGI si ferma, cielo e meteo restano come li ha lasciati l'host.

## 8. Le viste e la camera

View Control (con i suoi bit: solo i campi accesi cambiano; con un gruppo, a
tutte le viste del gruppo) e View Definition (il campo visivo in gradi, i
piani). **Senza View Control, la vista 0 è attaccata all'entità 0**,
l'ownship, nel suo punto di riferimento (la convenzione di CIGI).

**La camera la mette il subsystem delle entità**, non quello di CIGI:
`AttachCamera(chiave, spostamento, angoli, campo, nascondi)`. Il motivo è il
tremolio: in cabina di un aereo a 120 m/s, mezzo frame di differenza fra
l'attore e la camera sono un metro. Il subsystem delle entità calcola la posa
dell'attore e della camera con la stessa chiamata e lo stesso tempo.
**L'entità della vista non si disegna** (la camera è dentro di lei;
`geo.Cigi.HideEntity 0` per una vista esterna). Un `geo.Entities.Follow` stacca
la camera, e CIGI non se la riprende finché non glielo si dice
(`geo.Cigi.Camera 1`).

Una vista sola guida la camera. Le altre viste dell'host si aprono in
finestre loro con `geo.Cigi.ViewWindows 1` (o l'impostazione *Cigi View
Windows*): una SceneCapture per vista, `CIGI<n>`, attaccata alla sua entità con
la stessa formula della camera (`GetEntityViewPose`), con il campo di View
Definition (anche fuori asse) e lo specchio di *Mirror Mode*; il terreno le
vede tutte. Vedi `docs/viste-design.md`, sezione 6.

## 9. Le domande e le risposte

**HAT/HOT**: il punto è geodetico (quota sul mare) o negli assi di
un'entità. HOT = quota del terreno disegnato − geoide; HAT = quota del punto
sul mare − HOT. La risposta estesa porta anche la normale del terreno come
azimut (dal nord) ed elevazione (sull'orizzonte); il materiale è 0 (non ne
abbiamo). Dove il terreno non è caricato: non valida.

**Linee di vista**: un segmento (due punti) o un vettore (azimut ed
elevazione, distanza minima e massima; negli assi dell'entità sorgente se le
coordinate sono le sue). Si traccia contro il terreno disegnato e le forme
delle entità a schermo (M5). **L'entità sorgente non si conta** (la linea parte
dal suo occhio). La destinazione "negli assi di un'entità" è negli assi
dell'entità di destinazione se il suo id è valido, se no della sorgente.
Visibile = niente la taglia; se no la distanza dal punto di partenza, chi
(un'entità CIGI, o "non un'entità": terreno, o un'entità di un'altra sorgente
che per l'host non ha numero), e nell'estesa il punto (geodetico o negli assi
dell'entità di risposta) e la normale. Un colpo solo per domanda (`Count` 1).

**Periodiche**: Update Period n > 0 ripete la domanda ogni n messaggi
dell'host (CIGI conta i frame dell'IG; host e IG vanno insieme). La stessa
domanda con periodo 0 risponde una volta e ferma la periodica.

**Segmenti di collisione**: a ogni frame, per ogni segmento acceso, dalla
posa dell'entità; il colpo più vicino al primo estremo, saltando l'entità
stessa.

**Start of Frame**: il frame nostro (che cresce), l'ultimo frame dell'host, il
timestamp nostro, il modo e il database dell'host (non carichiamo database:
si conferma quello chiesto). Massimo 256 domande per frame (le altre si
contano e si scartano); un datagramma per frame.

## 10. Che cosa manca

* le viste su **più macchine** (un canale per macchina, nDisplay): con le
  istanze sincronizzate; su una macchina sola le viste in più ci sono
  (`geo.Cigi.ViewWindows`, `docs/viste-design.md`);
* Collision Volume e la sua notifica (le collisioni fra entità ci sono, M5:
  manca solo il pacchetto); Position Request/Response; Environmental
  Conditions Request/Response; Event Notification;
* i sensori (Sensor Control/Response), Trajectory Definition, Motion
  Tracker, Earth Reference Model, la simbologia di CIGI 3.3;
* il meteo regionale e di entità, la superficie del mare e del terreno
  (Sea/Terrain Surface Conditions), sabbia e polvere;
* nascondere una parte (Part Enable), la trasparenza (alpha), le animazioni
  delle entità (Animation State);
* i materiali (codici e maschere) nelle risposte;
* il caricamento dei database (si conferma quello chiesto).

La prova con un host vero (un simulatore, o il CIGI Host Emulator di
Boeing) non è stata fatta qui: non c'è né Unreal né un host.
