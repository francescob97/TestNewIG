# Capitolo 24 — HLA: parlare attraverso un intermediario

> Il terzo protocollo, il più grande: HLA, dove i simulatori non si parlano
> ma passano da un RTI. Il FOM, l'RPR-FOM che rifà DIS, la codifica con gli
> allineamenti, gli attributi che arrivano a pezzi, il federato su un thread
> suo, e un modulo che si compila anche senza RTI. Il capitolo di progetto è
> `docs/hla-design.md`; come provarlo è in `docs/hla-verifica.md`.

---

## L'idea in breve

DIS (capitolo 23) fissa i pacchetti: chiunque mandi una Entity State di 144
byte è capito. HLA fa il contrario: non fissa niente, se non **come ci si
mette d'accordo**. I simulatori si chiamano **federati**, insieme fanno una
**federazione**, e si parlano solo attraverso l'**RTI**, un programma di terze
parti che consegna a ognuno quello che ha chiesto. Che cosa esiste (oggetti
con attributi, interazioni con parametri) lo dice un file, il **FOM**.

Il FOM delle simulazioni militari è l'**RPR-FOM**: DIS rifatto in HLA. Gli
stessi numeri (i tipi, gli algoritmi, le classi delle parti), in strutture
diverse. Per questo il traduttore di HLA riusa gran parte di quello di DIS.

---

## 24.1 Il problema dell'RTI

Per parlare con un RTI bisogna includere le sue intestazioni e collegare le
sue librerie. Ogni RTI ha le sue (Pitch, MÄK, OpenRTI). Se GeoWorld ne
richiedesse uno, nessuno potrebbe compilarlo senza averlo installato.

La soluzione è in tre strati:

1. lo strato **puro** (la codifica, l'RPR-FOM, il traduttore) sta in
   GeoEntities e si prova senza niente;
2. il modulo **`GeoHla`** si compila **sempre**: la sua `Build.cs` cerca l'RTI
   nella variabile `GEOWORLD_HLA_RTI`, e se non lo trova definisce
   `WITH_GEOWORLD_HLA=0`. I comandi ci sono e dicono che cosa manca;
3. solo con l'RTI si compila il **federato** vero.

E c'è una quarta strada: un **gateway** DIS↔HLA, che quasi ogni RTI
commerciale ha. La federazione esce come DIS e GeoWorld la ascolta con
`geo.Dis.Listen`, senza ricompilare niente.

---

## 24.2 La codifica, con gli allineamenti

HLA codifica i dati big-endian come DIS, ma con una regola in più: ogni campo
di un record comincia a un multiplo del suo **confine** (1, 2, 4 o 8 byte), e
in mezzo si mettono zeri. Ecco Spatial, la posizione di un'entità, con
l'algoritmo FPW:

```
offset  0      algoritmo (2)
        1-7    imbottitura  (dopo viene un double: si va a 8)
        8-31   posizione X, Y, Z (tre double)
        32     IsFrozen (un ottetto)
        33-35  imbottitura  (dopo viene un float: si va a 36)
        36-47  psi, theta, phi (tre float)
        48-59  velocita' (tre float)
```

In DIS gli stessi numeri stanno uno attaccato all'altro. Sbagliare un'
imbottitura vuol dire leggere la posizione spostata di qualche byte: entità ai
confini dell'universo. Per questo i test scrivono a mano un FPW byte per byte.

Spatial è un **record variante**: l'algoritmo decide che cosa viene dopo
l'assetto (niente se l'entità è ferma; la velocità per FP; anche
l'accelerazione e le velocità angolari per RV). Cinque forme: 48, 60, 72, 84,
72 byte.

---

## 24.3 Gli attributi arrivano a pezzi

In DIS ogni Entity State porta tutto. In HLA un federato manda solo **gli
attributi che sono cambiati**: Spatial a ogni soglia, il danno quando cambia,
il tipo e il nome quasi mai. Il traduttore tiene per ogni oggetto quello che
ha ricevuto finora, e:

- finché non ha il **tipo** e **Spatial**, non disegna niente (aspetta);
- un aggiornamento con Spatial è uno stato nuovo;
- un aggiornamento senza Spatial (solo il danno, le luci) passa come
  aggiornamento **senza stato**: il registro cambia l'aspetto e non tocca la
  posizione.

E quando un oggetto appare (*discover*), il federato chiede subito all'RTI
tutti i suoi attributi: il tipo e il nome altrimenti arriverebbero chissà
quando.

---

## 24.4 L'oggetto e il suo nome

In DIS l'identità è sito:applicazione:entità. In HLA è l'**oggetto**: l'RTI lo
dà con una maniglia e un **nome**. Le interazioni (lo sparo, la detonazione)
nominano chi spara e chi è colpito con quel nome: il traduttore tiene la
corrispondenza nome → oggetto. Se un oggetto non ha il Marking, il suo nome fa
da etichetta.

---

## 24.5 Il federato evocato

L'RTI può chiamare il federato quando vuole, da un suo thread (il modello
"immediato"), oppure solo quando il federato glielo chiede (il modello
**evocato**). GeoWorld usa il secondo: un thread suo fa

```
connect, crea la federazione (se non c'è), join, abbonati
ripeti:   evokeMultipleCallbacks(0,02 s ... 0,1 s)   <- qui dentro arrivano
          manda la camera, se c'è da mandare            discover, reflect,
          il battito al registro                        remove, interazioni
resign, disconnect
```

Così l'ambasciatore dell'RTI e il traduttore hanno **un solo proprietario**,
e non servono lucchetti: la stessa idea dei thread di DIS e CIGI.

---

## 24.6 Pubblicare

La camera diventa un oggetto Platform con la **stessa decisione** di DIS (1 m,
3 gradi, 5 s): la funzione che decide ora è separata da quella che scrive la
PDU, e la usano tutti e due. In più, siccome HLA manda solo quello che cambia:
**tutti** gli attributi la prima volta, al battito e quando cambia l'aspetto;
altrimenti **solo Spatial**.

---

## 24.7 Che cosa manca, e la prova che manca

- il **tempo** di HLA (federati regolati e vincolati): oggi l'ordine di arrivo;
- gli oggetti agganciati (`IsPartOf`), le persone con i loro stati, i sensori,
  la radio;
- e soprattutto la prova: la codifica è scritta dalla norma e provata con byte
  scritti a mano dagli stessi che hanno scritto il codice. Per DIS c'era
  open-dis, un'implementazione altrui; per HLA no. Il codice del federato non
  è mai stato compilato. La prima federazione vera dirà se è giusto.

---

## Riassunto

- HLA: i **federati** parlano attraverso un **RTI**; il **FOM** dice che cosa
  esiste. L'RPR-FOM è DIS rifatto in HLA.
- Il modulo `GeoHla` si compila **sempre**; il federato solo con un RTI
  (`GEOWORLD_HLA_RTI`). Senza: un gateway DIS↔HLA e `geo.Dis.Listen`.
- La codifica ha gli **allineamenti**: Spatial ha 7 byte di imbottitura dopo
  l'algoritmo e 3 dopo IsFrozen.
- Gli attributi arrivano **a pezzi**: si accumulano per oggetto.
- L'identità è l'**oggetto**, e le interazioni lo nominano per nome.
- Il federato è **evocato**: un thread, un proprietario, nessun lucchetto.
