# Capitolo 22 — CIGI: un simulatore comanda, GeoWorld disegna

> Il primo protocollo vero: CIGI, quello nato apposta per i generatori di
> immagini. I byte di un messaggio, la vita di un frame, come un pacchetto
> diventa un'entità che si muove, il cielo e il meteo dell'host, la camera in
> cabina, le domande sul terreno e le risposte. Il capitolo di progetto è
> `docs/cigi-design.md`; come provarlo è in `docs/cigi-verifica.md`.

---

## L'idea in breve

Nel capitolo 20 le entità arrivavano da una memoria condivisa: una fotografia
di tutto, rifatta dieci volte al secondo. Un simulatore vero, invece, parla un
**protocollo**. CIGI (*Common Image Generator Interface*, SISO-STD-013) divide
il mondo in due:

- l'**host** è il simulatore: decide tutto (dove sta l'aereo, che ore sono,
  se piove);
- l'**IG** (*Image Generator*) è chi disegna: obbedisce, e risponde alle
  domande che solo lui sa rispondere ("a che quota è il terreno sotto di me?").

GeoWorld diventa un IG. Il lavoro si divide come sempre in due strati: uno
**puro** (i byte e il loro significato, provato senza Unreal) e uno **Unreal**
(il socket, il cielo, la camera). E, come per la memoria condivisa, un
**host finto** in Python per provare tutto senza un simulatore.

---

## 22.1 La vita di un frame

```
   HOST (simulatore)                                IG (GeoWorld)
   ─────────────────                                ─────────────
   frame 41 ──── IG Control, Entity Control ×8,  ──▶ porta 8004
                 Articulated Part, HAT/HOT Request
                                                     disegna il frame
            ◀── Start of Frame (frame IG 977,     ──── porta 8005
                 "ultimo host: 41"), HAT/HOT Response
   frame 42 ──── ...
```

A ogni frame l'host manda **un messaggio**: un datagramma UDP fatto di
**pacchetti** uno dopo l'altro. Il primo è sempre `IG Control` (il numero del
frame, il tempo, il modo); poi quello che serve. L'IG risponde con un messaggio
che comincia con `Start of Frame` e porta le risposte alle domande.

Ogni pacchetto comincia con due byte: il **numero** (l'*opcode*: 2 è Entity
Control, 24 HAT/HOT Request...) e la **lunghezza**. Così chi non conosce un
pacchetto lo salta: legge la lunghezza e va avanti. È il modo in cui un
protocollo può crescere senza rompere chi c'era prima.

---

## 22.2 I byte

Un `Entity Control` è lungo 48 byte. Eccone l'inizio, per l'entità 513 a
latitudine 45°:

```
offset  0  1  2  3  4  5  6  7  8  9 ...  24 25 26 27 28 29 30 31
       02 30 02 01 49 20 FF 00 00 0C ...  40 46 80 00 00 00 00 00
       │  │  └─┬─┘ │  │  │        └┬┘      └──────────┬──────────┘
       │  │   513  │  │  alpha    tipo 12        45,0 (double)
       │  48       │  byte 5: bit 5 = estrapolazione
       opcode 2    byte 4: stato 1, collisione (bit 3), al suolo 2 (bit 5-6)
```

### L'ordine dei byte e il numero magico

Il numero 513 si scrive `02 01` (big-endian: il byte alto prima) o `01 02`
(little-endian). CIGI lascia scegliere a chi manda, e mette nei byte 6-7 di
`IG Control` un **numero magico**, 0x8000: se arriva `80 00` l'host scrive
big-endian, se `00 80` little-endian. Chi legge lo guarda e si regola. Noi
leggiamo byte per byte (`FReader`), quindi la cosa funziona su qualunque
processore; e rispondiamo **nell'ordine dell'host**, per gentilezza.

### I campi a bit

Un byte può portare più cose: nel byte 4 di Entity Control lo stato (bit 0-1),
l'aggancio a una madre (bit 2), la collisione (bit 3), l'appoggio al suolo
(bit 5-6). Il bit 0 è il meno significativo. `0x49` = `0100 1001`: stato 1
(attiva), collisione, appoggio 2.

### Due scritture indipendenti

Gli offset sono il punto in cui è più facile sbagliare, e un errore di un byte
non lo vede nessun compilatore. Per questo i pacchetti sono scritti **due
volte**, da due lati che non si guardano: in C++ (`CigiPackets.h`) e in Python
(`geoworld/cigi.py`, con `struct` e le tabelle della specifica). Lo stesso
messaggio di prova esce **uguale byte per byte** (472 byte) dalle due parti.
Non è una prova assoluta (tutte e due potrebbero aver letto male la stessa
riga), ma un errore di offset dovrebbe essere nello stesso punto in tutte e
due.

---

## 22.3 Dal pacchetto all'entità

Un Entity Control dice: id, tipo, stato, latitudine, longitudine, quota,
imbardata, beccheggio, rollio. Il traduttore (`CigiTranslator.h`) ne fa un
`FEntityUpdate`, la forma canonica del capitolo 20:

- la **posizione** in ECEF; la quota di CIGI è **sul mare**, e la alza il
  registro con il geoide (come per la memoria condivisa);
- l'**orientamento** dagli angoli **locali** (rispetto al nord e
  all'orizzonte del punto): la trappola 2 del capitolo 20, già risolta;
- il **tipo** diventa il modello: la tabella ha le righe `cigi N`.

### CIGI dice le cose una volta

Qui c'è la prima differenza vera con la memoria condivisa. La fotografia della
memoria ha **tutte** le entità ogni volta; CIGI no: un'entità resta dov'è
finché l'host non la sposta, e un host educato non rimanda quelle ferme. Il
traduttore quindi **ricorda** (una mappa id → l'ultimo stato, le parti,
l'aspetto) e, poiché il registro toglie chi tace da 5 secondi, manda per ogni
entità **un battito vuoto** al secondo: "c'è ancora".

### Il moto fra un messaggio e l'altro

CIGI, di base, **non estrapola**: l'host manda la posizione a ogni frame e
l'IG la mette lì. Ma l'IG può andare a 120 Hz e l'host a 60: senza niente in
mezzo, l'aereo si muoverebbe a scatti. Tre casi:

1. l'host manda un **Rate Control**: "muovila tu a 120 m/s in avanti, gira di
   3°/s". È l'IG che deve muoverla, e lo fa l'estrapolazione del capitolo 20:
   le rate diventano una velocità, e il registro fa il resto;
2. l'host **permette** l'estrapolazione (un bit in IG Control e uno
   nell'Entity Control): la velocità si ricava dalla differenza fra le ultime
   due posizioni, e il moto diventa fluido;
3. altrimenti: dove dice l'host.

Il caso 2 nasconde una trappola. Se l'host ferma un aereo e smette di
mandarlo, l'ultima velocità è ancora lì, e l'estrapolazione lo farebbe volare
per sempre. Regola: **se l'host tace su un'entità per più di 0,1 s, si ferma
dove l'aveva messa**. In CIGI chi non riceve comandi sta fermo.

### Il tempo

`IG Control` porta un **timestamp** in unità di 10 µs, su 32 bit: dopo 2³² ×
10 µs = 11,9 ore ricomincia da zero. Come l'ora di DIS (capitolo 20), lo si
**srotola**: se il numero nuovo è molto più piccolo del vecchio, è passato un
giro.

### Madri e figlie

Un'entità può essere **agganciata** a un'altra (un missile sotto l'ala, un
pilota nell'abitacolo): allora latitudine, longitudine e quota non sono più
coordinate geografiche, ma lo spostamento in metri **negli assi della madre**
(avanti, destra, giù), e gli angoli sono rispetto a lei. Il registro lo sapeva
già fare (`FAttachment`, nato per questo nel capitolo 21). Una madre
**distrutta** porta via le figlie; una madre solo **inattiva** (nascosta) no.

---

## 22.4 Le parti e l'aspetto

`Articulated Part Control` muove una parte del modello (la torretta, il
carrello): sei assi, metri e gradi. Il descrittore del modello (capitolo 21)
lega l'id CIGI alla parte con `"cigi": 1`. Una sola attenzione: **la z di CIGI
è in giù, la nostra in su**. Si cambia segno nel traduttore, in un punto solo.

Le parti possono avere anche le loro **rate** ("la torretta gira a 10°/s").
Le integra il traduttore, che manda al rig solo posizioni: così un nuovo
Articulated Part riporta la parte esattamente dove l'host dice, e le rate
ripartono da lì.

Per **l'aspetto** (il danno, le luci, il motore) CIGI ha un pacchetto
generico, `Component Control`, con numeri che decide l'IG. I nostri: 0 danno,
1 motore, 2 luci (un bit per luce), 3 fumo, 4 fiamme, 5 fermo. Finché l'host
non manda le luci, le accende la notte (capitolo 21), anche se ha già mandato
il danno.

---

## 22.5 Il cielo e il meteo dell'host

- **Celestial Sphere**: ora, minuti, la data (scritta MMDDYYYY: 06152025 è il
  15 giugno 2025). L'ora è UTC (alcuni host mandano quella locale:
  `geo.Cigi.LocalTime 1`). Il cielo del capitolo 18 si mette a quell'ora e va
  avanti da solo fino al minuto dopo.
- **Atmosphere**: vento, temperatura, **visibilità**. La visibilità diventa una
  foschia: per Koschmieder la luce si spegne come exp(−σd), e si vede fino a
  dove resta il 2% del contrasto: σ = 3,912 / visibilità. Le estinzioni di
  foschia, nebbia e pioggia si **sommano**.
- **Weather Control**: CIGI ha strati (tre di nubi, pioggia, neve, nevischio,
  grandine, nebbia al suolo...). Il nostro meteo (capitolo 15) ha uno strato
  di nubi e una precipitazione: si prende lo strato di nubi che copre di più e
  la precipitazione più forte. La "gravità" di CIGI (0-5) diventa millimetri
  all'ora.

Gli host rimandano tutto questo a ogni frame: il traduttore confronta campo
per campo e dice "è cambiato" solo quando è vero. Rimettere le nuvole a ogni
frame le farebbe ricominciare.

---

## 22.6 La camera in cabina

CIGI ha le **viste**: `View Control` dice a quale entità è attaccata una vista
e con che spostamento e angoli; `View Definition` il campo visivo. Senza
niente, la vista 0 è attaccata all'entità 0 — l'**ownship**, il velivolo del
pilota.

Mettere la camera nel posto giusto sembra facile: la posa dell'entità, più lo
spostamento. Ma l'entità la muove un subsystem e la camera un altro, e se i
due la calcolano in due momenti diversi del frame, in cabina di un aereo a
120 m/s mezzo frame sono un metro: il mondo **trema**. La soluzione è far
calcolare tutte e due allo stesso subsystem, con lo stesso tempo:
`UGeoEntitySubsystem::AttachCamera`. Il subsystem CIGI dice solo "attacca la
camera lì".

E l'entità della vista **non si disegna**: la camera è dentro di lei.

Le altre viste dell'host (l'istruttore, un'altra entità) non toccano la
camera: con `geo.Cigi.ViewWindows 1` ognuna si apre in una finestra sua, con
la stessa formula della camera (capitolo 25).

---

## 22.7 Le domande

L'host sa tutto della simulazione, ma non sa com'è il terreno che l'IG
disegna. Allora chiede:

```
        ● punto (quota 1160 m sul mare)
        │
        │  HAT = 1160 − 160 = 1000 m   (Height Above Terrain)
        │
  ──────┴──────────── terreno: HOT = 160 m sul mare (Height Of Terrain)
  ~~~~~~~~~~~~~~~~~~~ geoide (il "mare")
  ─ ─ ─ ─ ─ ─ ─ ─ ─ ─ ellissoide (40 m sotto il geoide, qui)
```

- **HAT/HOT**: la quota del terreno sotto un punto, e quanto il punto gli sta
  sopra. Il terreno lo abbiamo sull'ellissoide, CIGI lo vuole sul mare: si
  toglie il geoide. La risposta estesa dice anche da che parte guarda il
  terreno (la normale: azimut ed elevazione);
- **linee di vista**: "da qui a lì si vede?", o "lungo questa direzione, fino
  a 10 km, che cosa si incontra?". Si traccia contro il terreno e le entità a
  schermo; l'entità da cui parte la linea non si conta (è il suo occhio);
- **segmenti di collisione**: segmenti attaccati a un'entità (il carrello);
  se toccano qualcosa, l'IG lo dice.

Una domanda può essere **periodica** ("rispondimi ogni 10 frame"): il
traduttore la ricorda e la rifà da solo.

Le risposte si calcolano nello strato puro con un `FWorld`: quattro funzioni
(il geoide, il terreno, la posa di un'entità, un segmento contro il mondo) che
in Unreal chiamano il terreno disegnato, e nei test un mondo finto (terreno
piatto, un'entità sferica). Così la geometria delle risposte è provata senza
Unreal.

---

## 22.8 I thread

```
 thread CIGI                                    game thread
 socket → leggi → traduci ─ entità ─ coda ──▶ registro, attori, camera
                          └ il resto ─ coda ──▶ cielo, meteo, viste,
                                                risposte → socket
```

Il thread di ricezione legge e traduce (il traduttore ha uno stato, e un
solo proprietario: niente lucchetti). Le entità vanno nella coda di tutte le
sorgenti, come quelle della memoria condivisa; il resto in una seconda coda.
Il game thread applica, risponde, e manda con lo **stesso socket**: UDP lo
permette da due thread.

---

## 22.9 Provarlo

```
Unreal (Play):     geo.Cigi.Listen
Pipeline>          geoworld demo-cigi
```

L'host finto manda la scena del capitolo 20 (due aerei, un elicottero, quattro
auto) più un carro che gira la torretta, a 60 frame al secondo; una volta al
secondo l'ora, l'atmosfera, uno strato di nuvole, e due domande periodiche
sull'ownship. Stampa le risposte che riceve. In Unreal la camera è nella
cabina dell'entità 0. `geo.Cigi.Status` dice tutto il resto.

---

## 22.10 Che cosa manca

- le viste su **più macchine** (una per canale): con le istanze
  sincronizzate. Su una macchina sola, `geo.Cigi.ViewWindows 1` apre una
  finestra per ogni altra vista dell'host (capitolo 25);
- alcuni pacchetti: Collision Volume, Position Request, Environmental
  Conditions, i sensori, le traiettorie, la simbologia;
- il meteo regionale, il mare e il terreno dell'host, sabbia e polvere;
- nascondere una parte, la trasparenza, le animazioni delle entità, i
  materiali nelle risposte;
- la prova con un **host vero**.

---

## Riassunto

- CIGI: l'**host** comanda, l'**IG** disegna e risponde. Un messaggio UDP per
  frame, fatto di pacchetti con numero e lunghezza; quelli sconosciuti si
  saltano.
- L'**ordine dei byte** lo dice il numero magico; si legge byte per byte.
- I pacchetti sono scritti **due volte** (C++ e Python): stessi 472 byte.
- CIGI dice le cose **una volta**: il traduttore ricorda, e manda un battito
  al registro.
- Fra un messaggio e l'altro: le **rate** (l'IG muove), le **differenze**
  (se permesso), e chi tace **si ferma**.
- La z delle parti di CIGI è in giù, la nostra in su: un segno, in un punto.
- Il meteo dell'host si **riassume** nel nostro, e si applica solo quando
  **cambia**.
- La camera in cabina la mette chi muove l'entità, nello **stesso frame**.
- Le risposte (HAT/HOT, linee di vista, collisioni) sono geometria pura,
  provata con un mondo finto.
