# Capitolo 23 — DIS: una rete senza capo

> Il secondo protocollo vero, e il più vecchio: DIS, dove ogni simulatore
> parla delle sue entità a tutti gli altri. Le PDU, tre scritture degli stessi
> byte, gli angoli e l'accelerazione negli assi del corpo, l'orologio di ogni
> simulatore, chi se ne va, gli spari; e la direzione opposta: GeoWorld che
> pubblica la sua camera. Il capitolo di progetto è `docs/dis-design.md`; come
> provarlo è in `docs/dis-verifica.md`.

---

## L'idea in breve

CIGI (capitolo 22) ha un capo: l'host comanda, l'IG obbedisce. DIS
(*Distributed Interactive Simulation*, IEEE 1278.1) no. È nato negli anni '90
per far combattere insieme simulatori di carri, aerei, elicotteri sparsi per
gli Stati Uniti, e la sua idea è semplice: **ognuno dice a tutti dove sono le
sue entità**, in broadcast. Chi vuole ascolta. Nessuno sa chi c'è finché non
lo sente.

Un IG in una rete DIS ascolta e disegna tutto. E, se vuole, **parla**: la
camera, o un velivolo pilotato da noi, diventa un'entità che gli altri vedono.

---

## 23.1 Una PDU

Il messaggio di DIS si chiama **PDU** (*Protocol Data Unit*). Le PDU che
servono a un IG sono quattro: **Entity State** (dove sta un'entità), **Entity
State Update** (lo stesso, più corto, di DIS 7), **Fire** (uno sparo),
**Detonation** (dove è arrivato).

Ogni PDU comincia con 12 byte:

```
 0  versione (7 = DIS 2012)        6-7 ... timestamp (4 byte)
 1  esercitazione                  8-9  lunghezza
 2  tipo (1 Entity State)          10   stato della PDU (DIS 7)
 3  famiglia (1 entità, 2 guerra)  11   zero
```

Poi il corpo. Una Entity State è lunga 144 byte: l'id (sito, applicazione,
entità), la fazione, il **tipo** (i sette numeri del capitolo 20: genere,
dominio, paese, categoria...), la velocità e la posizione in **ECEF**,
l'orientamento come tre **angoli rispetto agli assi ECEF**, l'aspetto (32
bit), l'**estrapolazione** (l'algoritmo, l'accelerazione, le velocità
angolari), il nome (11 caratteri). E in fondo, 16 byte ciascuno, i
**parametri variabili**: le parti che si muovono e i carichi.

Tutto **big-endian**, sempre: DIS non ha il numero magico di CIGI.

### Tre scritture degli stessi byte

Nel capitolo 22 i pacchetti erano scritti due volte, in C++ e in Python. Per
DIS c'è di meglio: **open-dis**, un'implementazione di DIS in Python che si
installa da PyPI e che non abbiamo scritto noi. Le tre PDU di prova escono
**uguali byte per byte** (344) da open-dis, dal nostro C++ e dal nostro
Python. Un errore di offset ora dovrebbe essere anche in un programma altrui.

---

## 23.2 Dalla PDU all'entità

Qui DIS è più semplice di CIGI: posizione e velocità sono già in ECEF, la forma
canonica del capitolo 20. Ma ha tre trappole sue.

### Gli angoli

ψ, θ, φ sono rispetto agli assi **ECEF**, non al nord del punto: è la trappola
2 del capitolo 20 (un aereo livellato verso nord all'equatore ha θ = −90°), già
risolta da `OrientationFromDisEuler`.

### Le parti

Una parte articolata ha una **classe** (un multiplo di 32: 4096 la torretta,
4416 il cannone) e una **metrica** (11 azimut, 13 elevazione, 9 la z...),
sommate in un numero solo. Due attenzioni: gli **angoli sono in radianti** (il
rig vuole gradi) e la **z è in giù** (la nostra in su). E DIS manda la lista
intera ogni volta: sostituisce quella di prima.

### L'accelerazione negli assi del corpo

Gli algoritmi di estrapolazione "B" (FPB, RPB, RVB, FVB) mandano
l'accelerazione **nel corpo**. La forma canonica la vuole **nel mondo**. Non
basta girarla con l'orientamento: un aereo in virata stabile ha, nel corpo,
velocità costante (accelerazione zero!), ma il mondo lo vede curvare. La
differenza è la centripeta, e la formula è il **teorema del trasporto**:

```
a_mondo = R (a_corpo + ω × v_corpo)
```

Il test lo prova: 100 m/s, 0,1 rad/s di imbardata, a_corpo = 0 → 10 m/s² verso
destra; estrapolato, mezzo giro dopo l'aereo è a un diametro (2 km).

---

## 23.3 L'orologio di ogni simulatore

Il timestamp di DIS è "dentro l'ora": 31 bit di 3600/2³¹ s (1,68 µs) e un bit
che dice se è l'ora UTC vera (assoluto) o l'orologio del simulatore (relativo).
Riparte da zero ogni ora: `FHourUnwrapper` del capitolo 20.

Ma in una rete DIS i simulatori sono **tanti**, e ognuno ha il suo orologio.
Per ognuno (sito:applicazione) si stima lo scarto con il nostro (`FClockSync`:
il ritardo più piccolo visto finora) e il tempo di ogni stato si porta nel
**nostro** orologio. Così il registro vede un tempo solo, anche se un
simulatore è avanti di mezz'ora rispetto a un altro.

---

## 23.4 Chi c'è e chi se ne va

In DIS non c'è "crea" e "distruggi". Un'entità esiste finché qualcuno ne
parla: un simulatore la ripete ogni 5 secondi anche se è ferma (il
**battito**), e se tace per **12 secondi** (2,4 battiti) se n'è andata. Oppure
l'aspetto dice "disattivata".

Il registro di GeoWorld toglie chi tace da 5 secondi: troppo poco per DIS. Il
traduttore allora tiene lui i conti: un battito vuoto al registro ogni secondo
per chi è vivo, e il "rimuovi" dopo 12 secondi. Per questo il thread lo chiama
anche quando non arriva niente.

---

## 23.5 L'aspetto

32 bit per dire come appare un'entità: il danno (2 bit), il fumo, le fiamme,
il motore, ferma, disattivata... e tre bit di luci che cambiano significato
con il dominio: su un carro sono fari, luci posteriori e stop; su un aereo
luci di atterraggio, di navigazione e anticollisione. Le luci di DIS sono
sempre "del protocollo": la notte non le accende al posto suo (capitolo 21).

---

## 23.6 Gli spari

Fire e Detonation non creano entità: sono **eventi**. GeoWorld li disegna (una
riga gialla, una sfera arancione) e li passa ai Blueprint (`OnFire`,
`OnDetonation`: un suono, un effetto, una camera che trema). Il **danno** no:
in DIS lo decide il simulatore del bersaglio, e lo manda nell'aspetto. È la
regola di DIS: **ognuno possiede le sue entità**.

---

## 23.7 Parlare: pubblicare la camera

La direzione opposta. `geo.Dis.Publish 1` e la camera del Play diventa
un'entità DIS (1:3001:1, "GEOWORLD").

Mandare la posizione a ogni frame sarebbe sprecato. In DIS si fa così: chi
ascolta estrapola con l'algoritmo che dichiariamo; **noi facciamo la stessa
estrapolazione** dell'ultimo stato mandato, e mandiamo uno stato nuovo solo
quando la verità se ne allontana più di una soglia (1 m, 3 gradi), o sono
passati 5 secondi.

```
 dritti a 100 m/s per 20 s:        5 PDU (la prima e i battiti)
 in virata a 6°/s, algoritmo FPW: 45 PDU (errore di chi ascolta mai sopra 1 m)
 la stessa virata con RVB:          5 PDU (RVB conosce la rotazione)
```

Due problemi pratici. La camera non ha una **velocità**: ha solo posizioni, un
frame dopo l'altro. La si ricava con le differenze, smussate (un filtro di
0,15 s), e le velocità angolari dalla rotazione fra due pose. E la camera
vive negli **assi di Unreal**: `OrientationFromActorAxes` la riporta alla forma
canonica (il contrario di quello che si fa per disegnare un'entità; provato
su 500 orientamenti).

Le nostre PDU tornano anche a noi (il broadcast arriva a tutti): il traduttore
salta il nostro sito:applicazione.

---

## 23.8 Provarlo

```
Unreal (Play):   geo.Dis.Listen
Pipeline>        geoworld demo-dis --to 127.0.0.1
Unreal:          geo.Dis.Publish 1
```

La rete finta manda la scena del capitolo 20 (con gli algoritmi di DIS veri:
RVB, RVW, RPW, FPW) e un carro che gira la torretta e ogni 15 secondi spara; e
stampa le entità degli altri: la nostra camera.

---

## 23.9 Che cosa manca

- le PDU di gestione (start, stop, crea, togli), la radio, i radar, l'IFF;
- un vero effetto di esplosione (oggi un segno e il delegato), la gerarchia
  delle parti, la tabella delle munizioni;
- **HLA**: il capitolo 24 (l'RPR-FOM è DIS sopra un RTI);
- la prova con una rete DIS **vera**.

---

## Riassunto

- DIS: **ognuno dice a tutti** dove sono le sue entità; nessun capo.
- PDU big-endian; le tre di prova uguali in open-dis, C++ e Python.
- Angoli rispetto a ECEF (trappola 2); parti in **radianti** e con la z in giù.
- L'accelerazione degli algoritmi "B" si riporta nel mondo con il **teorema
  del trasporto**.
- Un orologio stimato **per ogni simulatore**, tutto portato nel nostro.
- Un'entità vive finché se ne parla: il **battito** di 5 s, i **12 s** di
  silenzio.
- Gli spari sono eventi; il danno lo decide il bersaglio.
- Pubblicare: si manda solo quando chi ascolta **sbaglierebbe troppo**.
