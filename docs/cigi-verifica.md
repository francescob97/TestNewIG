# CIGI — come provarlo

> Le decisioni sono in `docs/cigi-design.md`; il racconto per chi impara in
> `docs/manuale/22-cigi.md`.

## 0. Cosa è già provato qui, senza Unreal

**C++** (`geocigi_tests`, 89 controlli):

1. **i pacchetti**: le misure della ICD (536 byte per sedici pacchetti
   dell'host, sei dell'IG), il numero magico nei due ordini, 45,0 con i byte
   di IEEE 754 all'offset 24 di Entity Control, i bit del byte 4 (stato,
   collisione, aggancio al suolo: `0x49`) e del byte 5 (estrapolazione),
   andata e ritorno di tutti i pacchetti in big-endian e little-endian;
2. **i messaggi rotti**: un pacchetto sconosciuto si salta e il successivo si
   legge; numero magico sbagliato, versione 2, lunghezza zero, pacchetto che
   esce, messaggio corto, primo pacchetto sbagliato: rifiutati con il motivo;
3. **le entità**: la chiave (sorgente, id), il modello = il tipo, la quota sul
   mare (e nel registro +50 m di geoide), l'imbardata 90 con il muso a est;
   l'estrapolazione per differenze (10 m in 0,1 s = 100 m/s, FPW, il tempo dal
   timestamp), l'entità che si ferma se l'host tace più di 0,1 s, il bit
   dell'entità che manca, il timestamp che ricomincia da zero;
4. **Rate Control**: nel mondo (50 m/s a nord, 10°/s, RPW), negli assi
   dell'entità senza un Entity Control (si riparte 50 m più a nord, 20 m/s
   avanti);
5. **aggancio**: la figlia 2 m davanti alla madre che guarda a est e 1 m sopra,
   nel registro; la madre distrutta porta via la figlia, la madre inattiva no;
   l'entità inattiva che rinasce con la torretta dov'era;
6. **articolazioni**: z in giù → in su, il DOF corto, la rate di una parte
   integrata (30 + 10°/s × 0,5 s = 35);
7. **componenti**: il danno senza toccare le luci (la notte le accende
   ancora), le luci `0b101`, una classe sconosciuta detta una volta sola;
8. **battito e standby**: un battito vuoto ogni secondo; standby toglie tutto e
   ignora gli Entity Control; un messaggio senza IG Control si scarta;
9. **ambiente**: 15/06/2025 alle 14:30, le stelle al 50%, visibilità e vento;
   le nuvole dello strato che copre di più (lo strato spento al 100% non
   conta), la pioggia di gravità 3 a 10 mm/h dappertutto, la nebbia al suolo,
   il meteo regionale ignorato; lo stesso ambiente al frame dopo non cambia
   niente; le date MMDDYYYY;
10. **viste e segmenti**: 80 × 50 gradi, solo i campi accesi, il gruppo, il
    segmento ricordato e dimenticato;
11. **domande**: una volta e periodiche (`01 11 01 11 01`), la periodica fermata
    con periodo 0;
12. **risposte** con un mondo finto (terreno piatto a 200 m ellissoidici,
    geoide 40 m, un'entità sferica di 5 m): HOT 160, HAT 1000, la normale a
    90°, negli assi dell'entità, il terreno che non c'è; linee di vista
    libera, tagliata dal terreno (il punto a 160 m sul mare), tagliata
    dall'entità (5 m prima del centro), dall'entità che non si conta, con la
    destinazione negli assi della sorgente, un vettore in giù (1000 m), verso
    est (495 m); un segmento di collisione; il messaggio di risposta riletto;
13. **il confronto con Python**: il messaggio di prova scritto qui e da
    `geoworld/cigi.py` è **lo stesso, byte per byte** (472 byte), e tradotto dà
    quello che deve.

Le mutazioni provate (il segno della z, l'ordine dei byte, gli assi delle
rate, il geoide nella HAT, il conto delle periodiche, l'elevazione della
normale, le differenze finite, il timestamp che gira, le figlie della madre
inattiva, le luci dette, la copertura, il gruppo delle viste, i bit delle
viste, la destinazione relativa, l'entità sorgente, il battito delle parti,
l'azimut, i bit di Entity Control e di LOS, l'offset dell'ultimo campo di LOS
Segment) fanno tutte fallire almeno un controllo.

**Python** (`tests/test_cigi.py`, 11 test): le misure della ICD scritte a mano,
il numero magico, gli offset di Entity Control, i campi a bit, la lettura (e
gli errori), le risposte dell'IG, il messaggio di prova nel repository uguale
a quello che il generatore scrive adesso, la scena (l'ownship è il primo
aereo, nello stesso punto), e **un giro vero su UDP** contro un IG finto in un
thread.

## 1. In Unreal: la prova con l'host finto

1. Compila (nuovi: `GeoCigiSubsystem`, `GeoCigiSource`; il modulo ora usa
   `Sockets` e `Networking`). Al primo avvio Windows può chiedere il permesso
   del firewall per l'editor: va dato (rete privata).
2. Play nel livello di Torino. Console: `geo.Cigi.Listen`. Risposta: "in
   ascolto sulla porta 8004".
3. Fuori: `Pipeline> geoworld demo-cigi`. Ogni 5 secondi stampa i messaggi
   mandati, le risposte ricevute, e le ultime risposte lette:
   `Start of Frame: IG frame N, ultimo host M`, `HAT/HOT 1: HAT ... m, HOT ... m`,
   `linea di vista 2: tagliata a ... m (terreno)`.
4. In Unreal la camera è in cabina dell'entità 0 (il primo aereo, che vira su
   Torino a 1500 m): l'aereo non si vede (ci si è dentro), l'orizzonte rolla
   con lui, il campo è 80 gradi. `geo.Cigi.HideEntity 0` per vederlo (la
   camera è 6 m davanti al punto di riferimento), `geo.Cigi.Camera 0` per
   riprendere la camera.
5. `geo.Cigi.Status`: l'host, il frame, le risposte mandate, il cielo (l'ora
   UTC del PC), l'atmosfera (30 km, vento 6 m/s da ovest), il meteo (nuvole
   35% a 2000 m). `geo.Entities.List`: le entità `CIGI 0`, `CIGI 1`... con la
   sorgente "CIGI :8004".
6. Il carro (`CIGI 50`) a 200 m a nord del centro gira la torretta (6°/s) e
   alza e abbassa il cannone, se la tabella dei modelli ha `cigi 12` e il
   descrittore le parti `"cigi": 1` e `2` (il carro di Blender della fixture
   le ha).
7. Fermando `demo-cigi`: dopo 2 s niente più Start of Frame, dopo 5 s le
   entità se ne vanno.

**Con l'host su un'altra macchina**: `geoworld demo-cigi --ig <indirizzo del
PC con Unreal>`; le risposte tornano all'indirizzo da cui l'host scrive, alla
porta 8005.

## 2. Che cosa guardare

| Che cosa | Come | Atteso |
|---|---|---|
| L'ordine dei byte | `demo-cigi` scrive big-endian | le entità al posto giusto (un ordine sbagliato le manderebbe a latitudini assurde) |
| Le quote | `geo.Entities.List` con il dataset dell'acqua aperto | la quota disegnata = quella dell'host + il geoide |
| La cabina | un giro dell'aereo | niente tremolio fra camera e mondo; l'orizzonte rolla di ~26° |
| HAT/HOT | le stampe di `demo-cigi` | HOT la quota del terreno sul mare a Torino (~240 m); HAT = 1500 − HOT |
| Linea di vista | 30° in giù da 1500 m | tagliata dal terreno a circa (1500 − HOT) / sin 30° |
| L'ora | `geo.Sky.Status` | l'ora UTC del PC (con `geo.Cigi.LocalTime 1`, quella locale) |
| Lo standby | un host che manda il modo 0 | tutte le entità tolte |

## 3. Rischi di compilazione e di comportamento

| Dove | Rischio |
|---|---|
| `FUdpSocketBuilder` (`Common/UdpSocketBuilder.h`, modulo Networking) | i nomi dei metodi (`AsNonBlocking`, `AsReusable`, `BoundToPort`, `WithReceiveBufferSize`) |
| `FSocket::Wait`, `RecvFrom`, `SendTo` | le firme; `FInternetAddr::SetPort`, `ToString(true)` |
| `TQueue<FGeoCigiFrame, EQueueMode::Spsc>` | un tipo con `std::map` e `std::vector` dentro: si muove, non si copia |
| `UGeoCigiSubsystem` con membri `std::map` | UHT li ignora (non sono `UPROPERTY`) |
| `PlayerCameraManager->SetFOV` | con un pawn che ha la sua camera, il campo potrebbe essere di quella |
| `SetControlRotation` con il rollio | alcuni pawn tolgono il rollio dalla camera: allora l'orizzonte non rolla |
| `Actor->SetActorHiddenInGame` | le luci e il puntino da lontano dell'entità nascosta sono componenti suoi: si nascondono con lei |
| la porta 8004 | già usata da un altro IG sulla stessa macchina: `geo.Cigi.Listen 8014` (e l'host lì) |
