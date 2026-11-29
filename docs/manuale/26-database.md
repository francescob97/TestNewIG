# Capitolo 26 — Il database: da dati liberi a un mondo, e i materiali per i sensori

> Come si fa un database con due bat: le fonti libere, i profili, scaricare
> solo quello che è cambiato, ricostruire solo gli strati toccati, il terreno
> ritagliato sull'area. E lo strato nuovo dei materiali: perché un sensore
> vuole sapere di che cosa è fatto il suolo, da dove lo si ricava, le
> proprietà fisiche, la piramide bucata. E come si divide il lavoro fra tre
> macchine (una che scarica, una offline che costruisce, una per Unreal). Il
> capitolo di progetto è `docs/database-design.md`; come provarlo è in
> `docs/database-verifica.md`; le tre macchine in `docs/tre-macchine.md`.

---

## L'idea in breve

Un simulatore professionale ha un **database**: tutto quello che serve a
disegnare un'area, preparato prima, nel formato che l'IG legge in fretta.
GeoWorld ne ha sette strati (terreno, ortofoto, strade, acqua, vegetazione,
edifici, materiali), ognuno con il suo comando. Qui li si mette in fila:

```
scarica-database.bat      i dati di partenza (o quelli cambiati)
costruisci-database.bat   gli strati (o quelli toccati)
geo.Database.Open         in Unreal, tutto
```

---

## 26.1 Le fonti

Tutte libere e senza account: il **Copernicus DEM** (30 m, le quote), le scene
**Sentinel-2** dell'estate (10 m, i colori; le nuvole si tolgono con la
classificazione delle scene stesse, capitolo 7), **OpenStreetMap** (strade,
fiumi, laghi, edifici), i **poligoni del mare** (la costa chiusa in poligoni:
negli estratti regionali è fatta di linee aperte), **ESA WorldCover** (10 m: che
cosa copre il suolo).

Chi ha dati migliori (TINITALY a 10 m, le ortofoto della regione) li passa al
posto dei liberi: il resto non cambia.

---

## 26.2 Scaricare solo quello che è cambiato

Rilanciare il primo bat è il modo di aggiornare. Ogni fonte ha il suo
carattere:

- le quote, WorldCover e le scene di un anno **non cambiano**: se il file c'è,
  è quello;
- OpenStreetMap e il mare **cambiano ogni giorno**. Come si sa se il file che
  si ha è vecchio, senza riscaricarlo? Si chiede al server solo
  l'**intestazione** (una richiesta `HEAD`): l'**ETag** (un'impronta del file)
  o la data di modifica e la lunghezza. Accanto a ogni file scaricato le si
  ricorda (`<file>.info.json`): se il server dice le stesse cose, il file è
  quello.

Un dettaglio che conta: un download interrotto lascia un pezzo (`.part`) e si
riprende da lì. Ma se nel frattempo sul server c'è una versione nuova,
riprendere attaccherebbe la seconda metà di un file alla prima metà di un
altro. Quindi anche il pezzo ricorda di che versione è, e se è cambiata si
ricomincia.

---

## 26.3 Ricostruire solo quello che è toccato

È lo stesso problema di `make`: chi dipende da chi, e cosa è cambiato. Ogni
strato ricorda l'**impronta dei suoi ingressi**: i file che usa (nome,
dimensione, versione), le opzioni, e la *generazione* degli strati su cui si
appoggia (un contatore che cresce a ogni strato finito). La versione di un
file scaricato è quella del server (l'ETag); di un file tuo, la data. Perché
non la data per tutti lo spiega il 26.8.

```
OSM nuovo  ──►  strade, acqua, edifici  ──►  materiali
                (terreno, ortofoto, vegetazione restano)
```

Se l'impronta è uguale lo strato si salta; se è cambiata si rifà **da capo**
(cancellando la sua cartella: non tutti i comandi si accorgono da soli che il
loro file d'ingresso è un altro); se lo strato era stato interrotto si
riprende.

Perché una generazione e non l'ora? Due rifacimenti nello stesso secondo
avrebbero la stessa ora, e chi sta sopra non se ne accorgerebbe: i test lo
hanno trovato.

Ed è anche il modo di andare **in parallelo**: dal grafo delle dipendenze si
vede chi può partire insieme. Le ortofoto e le strade non aspettano nessuno;
acqua, vegetazione ed edifici aspettano solo il terreno; i materiali tutti.
Lo scheduler fa partire fino a tre stadi insieme, ognuno in un processo suo (in
Python i thread non lavorano in parallelo sul calcolo), e divide i processori
fra loro. Lo stato lo scrive uno solo, il processo principale: due processi che
scrivono lo stesso file si cancellerebbero il lavoro a vicenda.

---

## 26.4 Il terreno solo dell'area

Le tile del Copernicus sono quadrati di **un grado** (~110 x 80 km). Per i
35 x 21 km dell'esempio si costruirebbe un quadrato intero: dieci volte il
necessario, e tutti gli altri strati prendono l'area dal terreno. Il comando
del terreno ha ora `--bbox`, e ogni strato riceve lo stesso riquadro.

---

## 26.5 Perché un sensore vuole i materiali

Di giorno l'occhio vede colori. Un **sensore** vede altro:

- all'**infrarosso termico** (8-14 µm) si vede il calore. Ogni superficie
  irraggia secondo la sua temperatura e la sua **emissività** (quanto è vicina a
  un corpo nero): l'acqua e la vegetazione 0,98, la lamiera 0,35. Una lamiera a
  20 °C sembra fredda, perché irraggia poco e **riflette il cielo**, che di notte
  è a −20 °C;
- la temperatura dipende dalla storia: una strada d'asfalto assorbe il sole
  (albedo 0,08) e lo restituisce di notte; un prato traspira e resta fresco; il
  mare cambia di un grado fra giorno e notte. Conta l'**inerzia termica**
  √(k ρ c): quanto una superficie resiste a cambiare temperatura;
- nel **vicino infrarosso** (~850 nm, i visori notturni) la clorofilla
  riflette moltissimo: gli alberi sono chiari, l'asfalto scuro;
- al **radar** conta la forma: gli spigoli dei palazzi rimandano l'onda indietro
  (le città brillano), l'acqua calma la riflette lontano (è nera).

Quindi ogni pixel ha un **materiale**, e ogni materiale queste proprietà
(ventuno materiali, valori tipici di letteratura da tarare con un sensore
vero).

---

## 26.6 Da dove viene il materiale

Il trucco è non inventare niente: si ricava da quello che il database ha già,
uno strato sopra l'altro.

1. **WorldCover** dà la base: bosco, campi, costruito, suolo nudo, neve...
2. il **terreno** distingue la roccia: suolo nudo ripido (più di 30 gradi) o in
   alta montagna;
3. l'**acqua** del database mette il mare e i laghi con la stessa riva che si
   disegna; il suolo nudo vicino al mare e in basso diventa sabbia;
4. le **strade** dipingono asfalto, sterrato, massicciata (non le gallerie,
   che dal cielo non si vedono, e non i sentieri: 1,5 m su pixel da 5 m
   dipingerebbero le montagne di ghiaia);
5. gli **edifici** mettono i tetti: tegole, piano, lamiera; i cortili restano
   quello che c'era.

Così il sensore e l'occhio vedono la **stessa** costa, le stesse strade, gli
stessi palazzi. Nei simulatori si chiama *correlazione* fra canali: se
all'infrarosso la strada fosse dieci metri più in là che nel visibile, il
pilota se ne accorgerebbe.

---

## 26.7 La piramide bucata

Le tile dei materiali vanno dal livello 14 (pixel da ~4,7 m) all'8 (~80 km). Un
livello si fa da quello sotto, 2 x 2 pixel → 1, con il materiale **più
frequente** (non la media: i materiali sono categorie, la media di asfalto e
prato non è niente). A parità vince quello che un sensore nota di più.

E qui c'è un'osservazione che fa risparmiare quasi tutto: se una tile è
**uniforme** (tutta mare, tutta bosco), nella madre il suo quarto ha lo stesso
materiale, perché il più frequente di quattro pixel uguali è quello. Allora la
tile non si scrive. Il runtime cerca la **tile più fine che c'è** sopra il
punto: dove c'è una strada trova il livello 14, in mare aperto il livello 8.
Attorno all'Italia ci sarebbero un milione di tile di solo mare: ne restano
poche decine.

(L'idea c'era in una forma più prudente: "uniforme e uguale alla madre
uniforme". Il test delle mutazioni ha mostrato che togliere la seconda
condizione non cambiava niente, e il ragionamento sopra spiega perché.)

---

## 26.8 Tre macchine

Scaricare vuole internet; costruire l'Italia vuole processori e ore. Se le due
cose stanno su macchine diverse (a casa la rete veloce, al lavoro la macchina
potente ma senza rete), in mezzo c'è una chiavetta:

```
A: scarica-database.bat, trasferisci.bat E:\GeoWorld
B: E:\GeoWorld\Pipeline\trasferisci.bat D:\GeoWorld, costruisci-database.bat
Unreal: lì, o pacchetto-unreal.bat per una terza macchina
```

Tre idee, tutte e tre da rendere solide (i dettagli in `docs/tre-macchine.md`):

1. **L'ambiente viaggia pronto.** La macchina offline non può scaricare
   Python, GDAL e il resto: le si porta la cartella dell'ambiente già fatta, e
   `geoworld.bat` guarda *prima* se l'ambiente c'è (e allora non serve
   neanche micromamba). Per riserva un **kit**: i pacchetti e l'elenco esatto
   delle versioni (`micromamba env export --explicit`), da cui l'ambiente si
   rifà con `--offline`.
2. **Una copia incrementale, e uno specchio.** Si copia solo quello che manca
   o è più nuovo, e non si cancella niente: un file più nuovo dall'altra parte
   vuol dire che forse si è sbagliata direzione, e lo si lascia. Tranne per
   l'ambiente: lì la copia è esatta, perché un pacchetto aggiornato lascerebbe
   in giro i file della versione vecchia (e un pacchetto vecchio ha file con
   date vecchie: la regola «più nuovo» non lo farebbe passare).
3. **La data non è un'impronta.** Se l'impronta degli ingressi guardasse la
   data dei file, la copia (FAT32 arrotonda a 2 secondi; certe copie mettono la
   data di oggi) farebbe ricostruire tutto alla macchina B. Un file scaricato
   è cambiato quando il server ne ha dato un altro: l'ETag, ricordato accanto
   al file, viaggia con lui.

E il pacchetto per Unreal scrive `DatabaseOnStart=Database/<profilo>`, un
percorso **relativo alla cartella del progetto**: la cartella si sposta dove si
vuole e al Play il database si apre da solo.

---

## 26.9 Che cosa manca

- usare i materiali in Unreal: il bilancio del calore della superficie per
  materiale e le viste dei sensori (infrarosso, visori notturni) — il passo
  dopo;
- aprire il database da solo al Play c'è già (Database On Start); il resto
  dell'automazione di Unreal (il progetto che si prepara da solo) viene dopo.

---

## Riassunto

- Un database: sette strati della stessa area, con **due bat** (scarica,
  costruisci) e **un comando** in Unreal.
- Scaricare solo quello che è cambiato: le intestazioni HTTP (ETag,
  Last-Modified) ricordate accanto ai file.
- Ricostruire solo quello che è toccato: l'**impronta degli ingressi** di ogni
  strato, e una **generazione** per chi ci si appoggia.
- Il terreno si ritaglia sull'area (`--bbox`).
- I sensori vogliono i **materiali**: emissività, albedo, vicino infrarosso,
  inerzia termica, radar.
- Il materiale si ricava dal database stesso (correlazione con l'occhio).
- La **piramide bucata**: le tile uniformi non si scrivono, vale la più fine
  che c'è.
- **Tre macchine**: l'ambiente viaggia pronto (e un kit per rifarlo senza rete),
  la copia è incrementale (e uno specchio per l'ambiente), l'impronta dei file
  scaricati è la versione del server, non la data.
